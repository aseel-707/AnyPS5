#include "prx/libSceNpCppWebApi/include/Api.hpp"
#include "prx/libSceNpCppWebApi/include/Internal.hpp"
#include <atomic>
#include <array>
#include <cerrno>
#include <condition_variable>
#include <limits>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include "SceTypes.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/include/Api.hpp"

template <typename T>
static int SetSessionScalar(void* self, std::size_t offset, const T* value, const char* function) {
    constexpr std::size_t Width = sizeof(T);
    static_assert(Width == 1 || Width == sizeof(int));
    const auto address = reinterpret_cast<std::uintptr_t>(self);
    if (!self || address > std::numeric_limits<std::uintptr_t>::max() - offset - Width)
        throw std::invalid_argument(std::string(function) + ": unwritable model");
    auto* target = reinterpret_cast<void*>(address + offset);
    std::array<std::uint8_t, Width + 1> field{};
    field.back() = 1;
    const int savedErrno = errno;
    const bool read = GuestCopyIn_nid_no_patch(field.data(), value, Width);
    const bool written = read && GuestWritable_nid_no_patch(target, field.size()) &&
                         GuestCopyOut_nid_no_patch(target, field.data(), field.size());
    errno = savedErrno;
    if (!read) throw std::invalid_argument(std::string(function) + ": unreadable value");
    if (!written) throw std::invalid_argument(std::string(function) + ": unwritable model");
    int result = 0;
    std::memcpy(&result, field.data(), Width);
    return result;
}

struct ErrnoGuard {
    int savedErrno = errno;
    ~ErrnoGuard() noexcept { errno = savedErrno; }
};

template <typename Callback>
struct ScopeRollback {
    Callback callback;
    bool active = true;
    ~ScopeRollback() noexcept {
        if (active) callback();
    }
    void Dismiss() noexcept { active = false; }
};

template <typename Callback>
static ScopeRollback<Callback> MakeRollback(Callback callback) {
    return ScopeRollback<Callback>{std::move(callback), true};
}

static bool GuestSpanValid(const void* pointer, const std::size_t bytes) {
    if (bytes == 0) return true;
    if (pointer == nullptr) return false;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer);
    return bytes - 1 <= std::numeric_limits<std::uintptr_t>::max() - address;
}

static const void* GuestOffsetConst(const void* base, const std::size_t offset, const std::size_t width, const char* function) {
    if (base == nullptr) GuestFault_nid_no_patch(function);
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - address) GuestFault_nid_no_patch(function);
    const auto target = reinterpret_cast<const void*>(address + offset);
    if (!GuestSpanValid(target, width)) GuestFault_nid_no_patch(function);
    return target;
}

static void* GuestOffsetMutable(void* base, const std::size_t offset, const std::size_t width, const char* function) {
    return const_cast<void*>(GuestOffsetConst(base, offset, width, function));
}

static void GuestRequireReadable(const void* source, const std::size_t bytes, const char* function) {
    if (bytes == 0) return;
    if (!GuestSpanValid(source, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard savedErrno;
    if (!GuestReadable_nid_no_patch(source, bytes)) GuestFault_nid_no_patch(function);
}

static void GuestRequireWritable(void* destination, const std::size_t bytes, const char* function) {
    if (bytes == 0) return;
    if (!GuestSpanValid(destination, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard savedErrno;
    if (!GuestWritable_nid_no_patch(destination, bytes)) GuestFault_nid_no_patch(function);
}

static void GuestCopyInChecked(void* destination, const void* source, const std::size_t bytes, const char* function) {
    if (bytes == 0) return;
    if (!GuestSpanValid(source, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard savedErrno;
    if (!GuestCopyIn_nid_no_patch(destination, source, bytes)) GuestFault_nid_no_patch(function);
}

static void GuestCopyOutChecked(void* destination, const void* source, const std::size_t bytes, const char* function) {
    if (bytes == 0) return;
    if (!GuestSpanValid(destination, bytes)) GuestFault_nid_no_patch(function);
    const ErrnoGuard savedErrno;
    if (!GuestWritable_nid_no_patch(destination, bytes) ||
        !GuestCopyOut_nid_no_patch(destination, source, bytes)) {
        GuestFault_nid_no_patch(function);
    }
}

template <typename T>
static T ReadGuestObject(const void* source, const char* function) {
    T value{};
    GuestCopyInChecked(&value, source, sizeof(T), function);
    return value;
}

template <typename T>
static void WriteGuestObject(void* destination, const T& value, const char* function) {
    GuestCopyOutChecked(destination, &value, sizeof(T), function);
}

template <typename T>
static T ReadGuestField(const void* base, const std::size_t offset, const char* function) {
    T value{};
    GuestCopyInChecked(&value, GuestOffsetConst(base, offset, sizeof(T), function), sizeof(T), function);
    return value;
}

template <typename T>
static void WriteGuestField(void* base, const std::size_t offset, const T& value, const char* function) {
    GuestCopyOutChecked(GuestOffsetMutable(base, offset, sizeof(T), function), &value, sizeof(T), function);
}

static bool ReadGuestBoolField(const void* base, const std::size_t offset, const char* function) {
    return ReadGuestField<std::uint8_t>(base, offset, function) != 0;
}

static void ZeroGuestBytes(void* destination, const std::size_t bytes, const char* function) {
    if (bytes == 0) return;
    GuestRequireWritable(destination, bytes, function);
    std::array<std::uint8_t, 256> zeros{};
    std::size_t written = 0;
    const auto base = reinterpret_cast<std::uintptr_t>(destination);
    while (written < bytes) {
        const std::size_t chunk = (bytes - written) < zeros.size() ? (bytes - written) : zeros.size();
        GuestCopyOutChecked(reinterpret_cast<void*>(base + written), zeros.data(), chunk, function);
        written += chunk;
    }
}

static constexpr std::size_t MaxGuestStringBytes = 16u * 1024u * 1024u;

static bool CopyGuestCString(const char* source, std::string& out, const char* function, bool* outOfMemory = nullptr) {
    if (outOfMemory != nullptr) *outOfMemory = false;
    out.clear();
    if (source == nullptr) GuestFault_nid_no_patch(function);
    constexpr std::size_t InitialLimit = 4096;
    constexpr std::size_t MaxLimit = MaxGuestStringBytes;
    std::size_t limit = InitialLimit;
    while (true) {
        int error = 0;
        {
            const ErrnoGuard savedErrno;
            error = CopyGuestString_nid_no_patch(source, limit, out);
        }
        if (error == 0) return true;
        if (error == 12) {
            if (outOfMemory != nullptr) {
                *outOfMemory = true;
                return false;
            }
            throw std::bad_alloc();
        }
        if (error == 63 && limit < MaxLimit) {
            limit = limit <= MaxLimit / 2 ? limit * 2 : MaxLimit;
            continue;
        }
        GuestFault_nid_no_patch(function);
    }
}

template <typename Payload, typename Rollback>
static void CommitGuestPayload(void* base, const std::size_t offset, const Payload& payload, Rollback& rollback, const char* function) {
    void* destination = GuestOffsetMutable(base, offset, sizeof(Payload), function);
    GuestCopyOutChecked(destination, &payload, sizeof(Payload), function);
    rollback.Dismiss();
}

static std::size_t StoredStringScanLimit(const std::uint64_t bufferSize) {
    if (bufferSize == 0 || bufferSize > std::numeric_limits<std::size_t>::max()) return MaxGuestStringBytes;
    const auto extent = static_cast<std::size_t>(bufferSize);
    return extent > MaxGuestStringBytes ? extent : MaxGuestStringBytes;
}

static std::uint64_t MeasureStoredGuestString(const CommonString& state, const char* function) {
    if (state.buffer == nullptr) return 0;
    constexpr std::size_t ChunkBytes = 4096;
    std::array<char, ChunkBytes> chunk{};
    const auto baseAddress = reinterpret_cast<std::uintptr_t>(state.buffer);
    const std::size_t maxScan = StoredStringScanLimit(state.bufferSize);
    std::size_t offset = 0;
    while (offset < maxScan) {
        if (baseAddress > std::numeric_limits<std::uintptr_t>::max() - offset) GuestFault_nid_no_patch(function);
        const auto current = baseAddress + offset;
        const std::size_t pageRemaining = ChunkBytes - (current % ChunkBytes);
        const std::size_t remaining = maxScan - offset;
        const std::size_t count = pageRemaining < remaining ? pageRemaining : remaining;
        GuestCopyInChecked(chunk.data(), reinterpret_cast<const void*>(current), count, function);
        if (const void* nul = std::memchr(chunk.data(), '\0', count)) {
            return static_cast<std::uint64_t>(offset + static_cast<std::size_t>(static_cast<const char*>(nul) - chunk.data()));
        }
        offset += count;
    }
    GuestFault_nid_no_patch(function);
    return 0;
}

static bool CompareGuestStringsEqual(const char* leftBuffer, const std::uint64_t leftBufferSize,
                                     const char* rightBuffer, const std::uint64_t rightBufferSize,
                                     const char* function) {
    if (leftBuffer == nullptr && rightBuffer == nullptr) return true;
    if (leftBuffer == nullptr) return ReadGuestObject<char>(rightBuffer, function) == '\0';
    if (rightBuffer == nullptr) return ReadGuestObject<char>(leftBuffer, function) == '\0';
    constexpr std::size_t ChunkBytes = 4096;
    std::array<char, ChunkBytes> leftChunk{};
    std::array<char, ChunkBytes> rightChunk{};
    const auto leftAddress = reinterpret_cast<std::uintptr_t>(leftBuffer);
    const auto rightAddress = reinterpret_cast<std::uintptr_t>(rightBuffer);
    const std::size_t leftLimit = StoredStringScanLimit(leftBufferSize);
    const std::size_t rightLimit = StoredStringScanLimit(rightBufferSize);
    const std::size_t scanLimit = leftLimit < rightLimit ? leftLimit : rightLimit;
    std::size_t offset = 0;
    while (offset < scanLimit) {
        if (leftAddress > std::numeric_limits<std::uintptr_t>::max() - offset ||
            rightAddress > std::numeric_limits<std::uintptr_t>::max() - offset) {
            GuestFault_nid_no_patch(function);
        }
        const auto leftCurrent = leftAddress + offset;
        const auto rightCurrent = rightAddress + offset;
        const std::size_t leftPageRemaining = ChunkBytes - (leftCurrent % ChunkBytes);
        const std::size_t rightPageRemaining = ChunkBytes - (rightCurrent % ChunkBytes);
        std::size_t count = leftPageRemaining < rightPageRemaining ? leftPageRemaining : rightPageRemaining;
        const std::size_t remaining = scanLimit - offset;
        if (count > remaining) count = remaining;
        GuestCopyInChecked(leftChunk.data(), reinterpret_cast<const void*>(leftCurrent), count, function);
        GuestCopyInChecked(rightChunk.data(), reinterpret_cast<const void*>(rightCurrent), count, function);
        const void* leftNul = std::memchr(leftChunk.data(), '\0', count);
        const void* rightNul = std::memchr(rightChunk.data(), '\0', count);
        const std::size_t leftLen = leftNul != nullptr
            ? static_cast<std::size_t>(static_cast<const char*>(leftNul) - leftChunk.data())
            : count;
        const std::size_t rightLen = rightNul != nullptr
            ? static_cast<std::size_t>(static_cast<const char*>(rightNul) - rightChunk.data())
            : count;
        if (leftLen != rightLen) return false;
        if (leftLen != 0 && std::memcmp(leftChunk.data(), rightChunk.data(), leftLen) != 0) return false;
        if (leftNul != nullptr) return true;
        offset += count;
    }
    GuestFault_nid_no_patch(function);
    return false;
}

static bool ReadStoredGuestString(const CommonString& state, std::string& out, const char* function, bool* outOfMemory = nullptr) {
    if (outOfMemory != nullptr) *outOfMemory = false;
    out.clear();
    if (state.buffer == nullptr) return true;
    if (state.bufferSize == 0) return CopyGuestCString(state.buffer, out, function, outOfMemory);
    if (state.bufferSize > SIZE_MAX) {
        if (outOfMemory != nullptr) {
            *outOfMemory = true;
            return false;
        }
        throw std::bad_alloc();
    }
    const auto extent = static_cast<std::size_t>(state.bufferSize);
    GuestRequireReadable(state.buffer, extent, function);
    try {
        out.resize(extent);
    } catch (const std::bad_alloc&) {
        if (outOfMemory != nullptr) {
            *outOfMemory = true;
            return false;
        }
        throw;
    }
    GuestCopyInChecked(out.data(), state.buffer, extent, function);
    const std::size_t nul = out.find('\0');
    if (nul != std::string::npos) {
        out.resize(nul);
        return true;
    }
    return CopyGuestCString(state.buffer, out, function, outOfMemory);
}

static void* GuestAtomicTarget(void* object, const std::size_t offset, const char* function) {
    void* target = GuestOffsetMutable(object, offset, sizeof(std::int32_t), function);
    if (reinterpret_cast<std::uintptr_t>(target) % alignof(std::int32_t) != 0) GuestFault_nid_no_patch(function);
    GuestRequireWritable(target, sizeof(std::int32_t), function);
    return target;
}

static std::int32_t GuestAtomicAddRef(void* object, const std::size_t offset, const char* function) {
    void* target = GuestAtomicTarget(object, offset, function);
    return std::atomic_ref<std::int32_t>(*static_cast<std::int32_t*>(target)).fetch_add(1) + 1;
}

static std::int32_t GuestAtomicSubRef(void* object, const std::size_t offset, const char* function) {
    void* target = GuestAtomicTarget(object, offset, function);
    return std::atomic_ref<std::int32_t>(*static_cast<std::int32_t*>(target)).fetch_sub(1);
}

static void GuestAtomicStoreRef(void* object, const std::size_t offset, const std::int32_t value, const char* function) {
    void* target = GuestAtomicTarget(object, offset, function);
    std::atomic_ref<std::int32_t>(*static_cast<std::int32_t*>(target)).store(value);
}

static void* GuestIntrusivePtrObject(const IntrusivePtr* self, const char* function) {
    return ReadGuestObject<IntrusivePtr>(self, function).object;
}

static bool GuestIntrusivePtrBool(const IntrusivePtr* self, const char* function) {
    return ReadGuestObject<IntrusivePtr>(self, function).object != nullptr;
}

static void GuestIntrusivePtrReset(IntrusivePtr* self, const char* function) {
    const IntrusivePtr empty{};
    WriteGuestObject(self, empty, function);
}

static void GuestIntrusivePtrInit(IntrusivePtr* self, void* object, void (APS5_VABI* deleter)(void*), void* libContext, const char* function) {
    const IntrusivePtr value{object, deleter, libContext};
    WriteGuestObject(self, value, function);
}

static void* GuestIteratorElement(const void* self, const char* function) {
    return ReadGuestObject<CommonIterator>(self, function).element;
}

static void GuestIteratorInit(void* iterator, void* element, const char* function) {
    GuestRequireWritable(iterator, sizeof(CommonIterator), function);
    WriteGuestField<std::uint32_t>(iterator, 0, 0, function);
    WriteGuestField<void*>(iterator, 8, element, function);
}

static bool GuestConstIteratorNotEqual(const void* self, const void* other, const char* function) {
    const auto left = ReadGuestObject<CommonConstIterator>(self, function);
    const auto right = ReadGuestObject<CommonConstIterator>(other, function);
    return left.element != right.element;
}

template <typename T>
static void GuestSetScalarAndFlag(void* self, const std::size_t valueOffset, const std::size_t flagOffset, const T* value, const char* function) {
    const T copied = ReadGuestObject<T>(value, function);
    void* valueTarget = GuestOffsetMutable(self, valueOffset, sizeof(T), function);
    void* flagTarget = GuestOffsetMutable(self, flagOffset, 1, function);
    GuestRequireWritable(valueTarget, sizeof(T), function);
    GuestRequireWritable(flagTarget, 1, function);
    const std::uint8_t flag = 1;
    GuestCopyOutChecked(valueTarget, &copied, sizeof(T), function);
    GuestCopyOutChecked(flagTarget, &flag, 1, function);
}

static void GuestSetBoolAndFlag(void* self, const std::size_t valueOffset, const std::size_t flagOffset, const bool* value, const char* function) {
    const std::uint8_t copied = ReadGuestObject<bool>(value, function) ? 1 : 0;
    void* valueTarget = GuestOffsetMutable(self, valueOffset, 1, function);
    void* flagTarget = GuestOffsetMutable(self, flagOffset, 1, function);
    GuestRequireWritable(valueTarget, 1, function);
    GuestRequireWritable(flagTarget, 1, function);
    const std::uint8_t flag = 1;
    GuestCopyOutChecked(valueTarget, &copied, 1, function);
    GuestCopyOutChecked(flagTarget, &flag, 1, function);
}

static constexpr int SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN = static_cast<int>(0x80552907);
static constexpr std::size_t ReferenceCountOffset = 0;
static constexpr std::size_t VectorReferenceCountOffset = 0x30;
static constexpr std::uint64_t VectorBodyMagic = 0x434e507056656342ULL;
static constexpr int TransactionNotStarted = static_cast<int>(0x80553508);

static constexpr int TransactionInvalidArgument = static_cast<int>(0x80553503);
static constexpr int TransactionCallbackAlreadySet = static_cast<int>(0x80553507);
static constexpr std::size_t TransactionBodyCallbackOffset = 0x98;
static constexpr std::size_t TransactionBodyCallbackWithArgumentOffset = 0xa0;
static constexpr std::size_t TransactionBodyCallbackArgumentOffset = 0xa8;
static constexpr std::size_t TransactionBodyOptionOffset = 0x78;

struct TransactionBaseObject {
    void* libContext;
    unsigned char* body;
};

static int SetTransactionCallback(void* rawSelf, void* handler, void* handlerWithArgument, void* argument) {
    const auto self = ReadGuestObject<TransactionBaseObject>(rawSelf, __func__);
    if (self.libContext == nullptr || self.body == nullptr) return TransactionNotStarted;
    if (handler == nullptr || handlerWithArgument == nullptr) return TransactionInvalidArgument;
    std::array<void*, 2> callbacks{};
    GuestCopyInChecked(callbacks.data(), GuestOffsetConst(self.body, TransactionBodyCallbackOffset, sizeof(callbacks), __func__), sizeof(callbacks), __func__);
    if (callbacks[0] != nullptr && callbacks[1] != nullptr) return TransactionCallbackAlreadySet;
    std::array<void*, 3> updated{handler, handlerWithArgument, argument};
    GuestCopyOutChecked(GuestOffsetMutable(self.body, TransactionBodyCallbackOffset, sizeof(updated), __func__), updated.data(), sizeof(updated), __func__);
    return 0;
}

static int SetResponseInformationOption(void* rawSelf, void* option) {
    const auto self = ReadGuestObject<TransactionBaseObject>(rawSelf, __func__);
    if (self.libContext == nullptr || self.body == nullptr) return TransactionNotStarted;
    WriteGuestField(self.body, TransactionBodyOptionOffset, option, __func__);
    return 0;
}

static void* GetResponseInformationOption(const void* rawSelf) {
    const auto self = ReadGuestObject<TransactionBaseObject>(rawSelf, __func__);
    if (self.body == nullptr) return nullptr;
    return ReadGuestField<void*>(self.body, TransactionBodyOptionOffset, __func__);
}

static int GetResponseHeaders(const void* rawSelf, void* headers) {
    (void)headers;
    const auto self = ReadGuestObject<TransactionBaseObject>(rawSelf, __func__);
    if (self.libContext == nullptr || self.body == nullptr) return TransactionNotStarted;
    return TransactionNotStarted;
}

static constexpr int LibContextInvalidArgument = static_cast<int>(0x80553503);
static constexpr int LibContextOutOfMemory = static_cast<int>(0x80553504);
static constexpr int LibContextNotInitialized = static_cast<int>(0x80553502);
static constexpr int LibContextAlreadyInitialized = static_cast<int>(0x80553511);
static constexpr int LibContextUnsupported = static_cast<int>(0x80553519);

extern "C" {

static void ConstructParameter(void* self);
static int InitializeParameter(void* self, const std::uint64_t* context, bool argumentsPresent);
static int InitializeParameterWithBody(void* self, const std::uint64_t* context, bool textsPresent, const IntrusivePtr* body);
static int TerminateParameter(void* self);

static constexpr int ParameterNotInitialized = static_cast<int>(0x80553502);
static constexpr int ParameterInvalidArgument = static_cast<int>(0x80553503);
static constexpr int ParameterAlreadyInitialized = static_cast<int>(0x8055350f);
static constexpr int ParameterTerminatedUninitialized = static_cast<int>(0x80553510);
static constexpr int ParameterBodyMissing = static_cast<int>(0x80553512);

struct ParameterObject {
    void* base;
    const void* implementation;
};

static constexpr unsigned char ParameterImplementation = 0;

static void ConstructParameter(void* self) {
    const ParameterObject empty{};
    WriteGuestObject(self, empty, __func__);
}

static int InitializeParameter(void* self, const std::uint64_t* context, const bool argumentsPresent) {
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation != nullptr) return ParameterAlreadyInitialized;
    if (!argumentsPresent) return ParameterInvalidArgument;
    parameter.implementation = &ParameterImplementation;
    WriteGuestObject(self, parameter, __func__);
    return 0;
}

static int SetParameterText(const void* self, const char* text) {
    if (ReadGuestObject<ParameterObject>(self, __func__).implementation == nullptr) return ParameterNotInitialized;
    return text == nullptr ? ParameterInvalidArgument : 0;
}

static int TerminateParameter(void* self) {
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterTerminatedUninitialized;
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    return 0;
}

static int InitializeParameterWithBody(void* self, const std::uint64_t* context, const bool textsPresent, const IntrusivePtr* body) {
    const int result = InitializeParameter(self, context, textsPresent);
    if (result != 0) return result;
    auto rollback = MakeRollback([self] {
        auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
        parameter.implementation = nullptr;
        WriteGuestObject(self, parameter, __func__);
    });
    if (body != nullptr && ReadGuestObject<IntrusivePtr>(body, __func__).object != nullptr) {
        rollback.Dismiss();
        return 0;
    }
    return ParameterBodyMissing;
}

static constexpr int ParameterOutOfMemory = static_cast<int>(0x80553504);

static constexpr std::size_t BoardDefinitionImplementationSize = 0x40;
static constexpr std::size_t ContainerImplementationSize = 0x88;

static CommonString* CommonStringAt(void* implementation, const std::size_t offset) {
    return reinterpret_cast<CommonString*>(static_cast<std::uint8_t*>(implementation) + offset);
}

static void ConstructCommonString(CommonString* self, void* libContext) {
    self->referenceCount = 0;
    self->buffer = nullptr;
    self->bufferSize = 0;
    self->libContext = libContext;
}

static void DestroyCommonString(CommonString* self) {
    std::free(self->buffer);
    self->buffer = nullptr;
    self->bufferSize = 0;
}

static int AssignCommonString(CommonString* self, const char* text) {
    if (text == nullptr) return ParameterInvalidArgument;
    std::string copied;
    bool outOfMemory = false;
    if (!CopyGuestCString(text, copied, __func__, &outOfMemory)) return ParameterOutOfMemory;
    const std::size_t length = copied.size();
    char* const oldBuffer = self->buffer;
    char* const buffer = static_cast<char*>(std::malloc(length + 1));
    if (buffer == nullptr) {
        self->buffer = oldBuffer;
        return ParameterOutOfMemory;
    }
    std::memcpy(buffer, copied.c_str(), length + 1);
    self->buffer = buffer;
    self->bufferSize = length + 1;
    std::free(oldBuffer);
    return 0;
}

static void* AllocateParameterImplementation(const std::size_t size) {
    return std::calloc(1, size);
}

static constexpr int ActivityInvalidArgument = static_cast<int>(0x80553503);
static constexpr int ActivityOutOfMemory = static_cast<int>(0x80553504);
static constexpr int ActivityAlreadyInitialized = static_cast<int>(0x8055350f);
static constexpr int ActivityNotInitialized = static_cast<int>(0x80553510);

struct ActivityParameter {
    void* base;
    void* state;
};

struct ActivityParameterState {
    int limit;
    int npServiceLabel;
};

static_assert(sizeof(ActivityParameter) == 0x10 && offsetof(ActivityParameter, state) == 0x08);

static void DestroyActivityParameter(void* rawSelf) {
    auto self = ReadGuestObject<ActivityParameter>(rawSelf, __func__);
    GuestRequireWritable(rawSelf, sizeof(ActivityParameter), __func__);
    void* const state = self.state;
    const ActivityParameter empty{};
    WriteGuestObject(rawSelf, empty, __func__);
    std::free(state);
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesC1Ev(void* rawSelf) {
    const ActivityParameter empty{};
    WriteGuestObject(rawSelf, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesC2Ev(void* rawSelf) {
    return _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesC1Ev(rawSelf);
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesD1Ev(void* rawSelf) {
    DestroyActivityParameter(rawSelf);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesD2Ev(void* rawSelf) {
    return _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivitiesD1Ev(rawSelf);
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivities10initializeEPNS1_6Common10LibContextENS7_12IntrusivePtrINS7_6VectorINS7_6StringEEEEE(void* rawSelf, void* libContext, const IntrusivePtr* accountIds) {
    (void)accountIds;
    if (libContext == nullptr) return ActivityInvalidArgument;
    auto self = ReadGuestObject<ActivityParameter>(rawSelf, __func__);
    if (self.base != nullptr || self.state != nullptr) return ActivityAlreadyInitialized;
    GuestRequireWritable(rawSelf, sizeof(ActivityParameter), __func__);
    auto* state = static_cast<ActivityParameterState*>(std::malloc(sizeof(ActivityParameterState)));
    if (state == nullptr) return ActivityOutOfMemory;
    auto rollback = MakeRollback([state] { std::free(state); });
    state->limit = 0;
    state->npServiceLabel = 0;
    self.base = libContext;
    self.state = state;
    WriteGuestObject(rawSelf, self, __func__);
    rollback.Dismiss();
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivities9terminateEv(void* rawSelf) {
    const auto self = ReadGuestObject<ActivityParameter>(rawSelf, __func__);
    if (self.base == nullptr) return ActivityNotInitialized;
    DestroyActivityParameter(rawSelf);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivities8setlimitEi(void* rawSelf, int limit) {
    const auto self = ReadGuestObject<ActivityParameter>(rawSelf, __func__);
    auto* state = static_cast<ActivityParameterState*>(self.state);
    if (state != nullptr) state->limit = limit;
}

void APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi28ParameterToGetUserActivities17setnpServiceLabelEi(void* rawSelf, int label) {
    const auto self = ReadGuestObject<ActivityParameter>(rawSelf, __func__);
    auto* state = static_cast<ActivityParameterState*>(self.state);
    if (state != nullptr) state->npServiceLabel = label;
}

int APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities11ActivityApi17getUserActivitiesEiRKNS5_28ParameterToGetUserActivitiesERNS1_6Common11TransactionINS9_12IntrusivePtrINS4_26GetUsersActivitiesResponseEEENSB_INS9_18ResponseHeaderBaseEEEEE(int user, const void* parameter, void* transaction) {
    (void)user;
    (void)parameter;
    (void)transaction;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities8Activity13getActivityIdEv(const void* self) {
    return static_cast<const std::byte*>(self) + 0x10;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities8Activity7getNameEv(const void* self) {
    return static_cast<const std::byte*>(self) + 0x30;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities8Activity9getHiddenEv(const void* self) {
    return ReadGuestField<bool>(self, 0x50, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities8Activity12matchIdIsSetEv(const void* self) {
    return ReadGuestField<bool>(self, 0x78, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities8Activity10getMatchIdEv(const void* self) {
    return static_cast<const std::byte*>(self) + 0x58;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi10Activities2V114UserActivities14UserActivities12getAccountIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

static constexpr std::size_t StringVectorReferenceCountOffset = 0x38;
static constexpr std::size_t ScalarVectorReferenceCountOffset = 0x20;
static constexpr int VectorOutOfMemory = static_cast<int>(0x80553504);

static_assert(sizeof(CommonIterator) == 0x10 && offsetof(CommonIterator, element) == 0x08);

static void* HostVectorBegin(void* out, const void* self, const std::int32_t elementKind, const char* function);
static void* HostVectorEnd(void* out, const void* self, const std::int32_t elementKind, const std::size_t elementSize, const char* function);
static void* HostIteratorAdvance(void* self, const std::size_t elementSize);
static bool HostIteratorNotEqual(const void* self, const void* other);
static std::uint64_t HostVectorSize(const void* self, const std::size_t elementSize, const char* function);
using IntrusivePtrDestroy = void (APS5_VABI*)(void*);
static void ReleaseIntrusivePtr(IntrusivePtr* self, const std::size_t referenceCountOffset, const char* function, IntrusivePtrDestroy destroy = nullptr);
static void* CopyMemberIntrusivePtr(void* out, const void* self, const std::size_t memberOffset, const std::size_t referenceCountOffset);
static void* CopyOnlineId(void* out, const void* self, const std::size_t memberOffset);

void* APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities26GetUsersActivitiesResponse8getUsersEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi10Activities2V114UserActivities14UserActivities13getActivitiesEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

static void* ReadIntrusivePtrObject(const IntrusivePtr* self) {
    if (!self) return nullptr;
    IntrusivePtr copy{};
    const int savedErrno = errno;
    const bool readable = GuestCopyIn_nid_no_patch(&copy, self, sizeof(copy));
    errno = savedErrno;
    return readable ? copy.object : nullptr;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEptEv(const IntrusivePtr* self) {
    return ReadIntrusivePtrObject(self);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEptEv(const IntrusivePtr* self) {
    return ReadIntrusivePtrObject(self);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEptEv(const IntrusivePtr* self) {
    return ReadIntrusivePtrObject(self);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_10Activities2V114UserActivities14UserActivitiesEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_10Activities2V114UserActivities14UserActivitiesEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_10Activities2V114UserActivities8ActivityEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_10Activities2V114UserActivities14UserActivitiesEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_10Activities2V114UserActivities8ActivityEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEEneERKSA_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEEneERKSA_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities14UserActivitiesEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_10Activities2V114UserActivities8ActivityEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE(void* self, void* context) {
    (void)self;
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv(void* self) {
    (void)self;
    return TransactionNotStarted;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122GetRankingResponseBody10getEntriesEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody10setCommentEPKc() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody12setSmallDataEPKvm() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody15setNeedsTmpRankERKb() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody19setComparedDateTimeERK10SceRtcTick() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody7setPcIdERKi() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V129RecordScoreRequestBodyFactory6createEPNS1_6Common10LibContextElPNS5_12IntrusivePtrINS3_22RecordScoreRequestBodyEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi10getRankingEiRKNS4_21ParameterToGetRankingERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_22GetRankingResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi21ParameterToGetRankingC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi21ParameterToGetRankingD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi22getLargeDataByObjectIdEiRKNS4_33ParameterToGetLargeDataByObjectIdERNS1_6Common21DownStreamTransactionINS8_12IntrusivePtrINS4_37GetLargeDataByObjectIdResponseHeadersEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi33ParameterToGetLargeDataByObjectId10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* objectId) {
    return InitializeParameter(self, context, objectId != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi33ParameterToGetLargeDataByObjectId9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi33ParameterToGetLargeDataByObjectIdC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi33ParameterToGetLargeDataByObjectIdD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi18getBoardDefinitionEiRKNS4_29ParameterToGetBoardDefinitionERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_30GetBoardDefinitionResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi29ParameterToGetBoardDefinition10initializeEPNS1_6Common10LibContextEi(void* self, const std::uint64_t* context, int boardId) {
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation != nullptr) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* implementation = AllocateParameterImplementation(BoardDefinitionImplementationSize);
    if (implementation == nullptr) return ParameterOutOfMemory;
    auto rollback = MakeRollback([implementation] { std::free(implementation); });
    *static_cast<std::int32_t*>(implementation) = boardId;
    ConstructCommonString(CommonStringAt(implementation, 0x08), const_cast<std::uint64_t*>(context));
    parameter.implementation = implementation;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi29ParameterToGetBoardDefinition9terminateEv(void* self) {
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* implementation = const_cast<void*>(parameter.implementation);
    DestroyCommonString(CommonStringAt(implementation, 0x08));
    std::free(implementation);
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi29ParameterToGetBoardDefinitionC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi29ParameterToGetBoardDefinitionD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi11recordScoreEiRKNS4_22ParameterToRecordScoreERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_23RecordScoreResponseBodyEEENSA_INS4_26RecordScoreResponseHeadersEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi15recordLargeDataEiRKNS4_26ParameterToRecordLargeDataERNS1_6Common19UpStreamTransactionINS8_12IntrusivePtrINS3_27RecordLargeDataResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi22ParameterToRecordScore10initializeEPNS1_6Common10LibContextEiNS6_12IntrusivePtrINS3_22RecordScoreRequestBodyEEE(void* self, const std::uint64_t* context, int boardId, const IntrusivePtr* body) {
    (void)boardId;
    return InitializeParameterWithBody(self, context, true, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi22ParameterToRecordScore22setxPsnAtomicOperationENS5_19XPsnAtomicOperationE() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi22ParameterToRecordScore9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi22ParameterToRecordScoreC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi22ParameterToRecordScoreD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi26ParameterToRecordLargeData10initializeEPNS1_6Common10LibContextEiNS5_19XPsnAtomicOperationEPKc(void* self, const std::uint64_t* context, int boardId, int operation, const char* objectId) {
    (void)boardId;
    (void)operation;
    return InitializeParameter(self, context, objectId != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi26ParameterToRecordLargeData9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi26ParameterToRecordLargeDataC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19RecordApi26ParameterToRecordLargeDataD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi12downloadDataEiRKNS4_23ParameterToDownloadDataERNS1_6Common21DownStreamTransactionINS8_12IntrusivePtrINS4_27DownloadDataResponseHeadersEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}



void* APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead19getPlayerAttributesEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x68, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V115LocationFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_8LocationEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V116AttributeFactory6createEPNS1_6Common10LibContextEPKcNS3_13AttributeTypeES9_PNS5_12IntrusivePtrINS3_9AttributeEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody10getPlayersEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x80, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody10getPlayersEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xa0, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody19getTicketAttributesEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x80, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V121PlayerForTicketCreate10setNatTypeERKi(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V121PlayerForTicketCreate11setTeamNameEPKc(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V121PlayerForTicketCreate19setPlayerAttributesERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_9AttributeEEEEE(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V123SubmitTicketRequestBody11setLocationERKNS1_6Common12IntrusivePtrINS3_8LocationEEE(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V123SubmitTicketRequestBody19setTicketAttributesERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_9AttributeEEEEE(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V128PlayerForTicketCreateFactory6createEPNS1_6Common10LibContextERKmNS3_8PlatformEPNS5_12IntrusivePtrINS3_21PlayerForTicketCreateEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V130SubmitTicketRequestBodyFactory6createEPNS1_6Common10LibContextEPKcRKNS5_6VectorINS5_12IntrusivePtrINS3_21PlayerForTicketCreateEEEEEPNSB_INS3_23SubmitTicketRequestBodyEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api12cancelTicketEiRKNS4_23ParameterToCancelTicketERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api12submitTicketEiRKNS4_23ParameterToSubmitTicketERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_24SubmitTicketResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api19ParameterToGetOffer10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* id) {
    return InitializeParameter(self, context, id != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api19ParameterToGetOffer9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api19ParameterToGetOfferC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api19ParameterToGetOfferD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api20ParameterToGetTicket10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* id) {
    return InitializeParameter(self, context, id != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api20ParameterToGetTicket7setviewEPKc(void* self, const char* view) {
    return SetParameterText(self, view);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api20ParameterToGetTicket9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api20ParameterToGetTicketC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api20ParameterToGetTicketD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToCancelTicket10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* id) {
    return InitializeParameter(self, context, id != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToCancelTicket9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToCancelTicketC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToCancelTicketD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToSubmitTicket10initializeEPNS1_6Common10LibContextENS6_12IntrusivePtrINS3_23SubmitTicketRequestBodyEEE(void* self, const std::uint64_t* context, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, true, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToSubmitTicket9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToSubmitTicketC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api23ParameterToSubmitTicketD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api8getOfferEiRKNS4_19ParameterToGetOfferERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_20GetOfferResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V13Api9getTicketEiRKNS4_20ParameterToGetTicketERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_21GetTicketResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11Matchmaking2V18Location16setGameSessionIdEPKc(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x19);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead11getPlatformEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0x30, __func__));
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead11getTeamNameEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x38);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead13onlineIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x2d, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead13platformIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x34, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead13teamNameIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x58, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead14accountIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x18, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V113PlayerForRead21playerAttributesIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x80, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x19);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead11getPlatformEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0x30, __func__));
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead11getTeamNameEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x38);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead11getTicketIdEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x60);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead13onlineIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x2d, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead13platformIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x34, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead13teamNameIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x58, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead13ticketIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x80, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V118PlayerForOfferRead14accountIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x18, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody10getOfferIdEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x30);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody11getLocationEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xa8, ReferenceCountOffset);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody11statusIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0xa0, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody12offerIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x50, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody12playersIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x98, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody13locationIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0xc0, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody14getRulesetNameEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x58);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody16rulesetNameIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x78, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody18getCreatedDateTimeEv(void* self) {
    return ReadGuestField<std::uint64_t>(self, 0xe8, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody18getUpdatedDateTimeEv(void* self) {
    return ReadGuestField<std::uint64_t>(self, 0xf8, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody20createdDateTimeIsSetEv(void* self) {
    return ReadGuestBoolField(self, 0xf0, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody20updatedDateTimeIsSetEv(void* self) {
    return ReadGuestBoolField(self, 0x100, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V120GetOfferResponseBody9getStatusEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0x9c, __func__));
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody11getTicketIdEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x30);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody11statusIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0xc0, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody12getSubmitterEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xf0, ReferenceCountOffset);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody12playersIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0xb8, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody13ticketIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x50, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody14getRulesetNameEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x58);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody14submitterIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x108, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody16rulesetNameIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x78, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody18getCreatedDateTimeEv(void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x130, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody18getUpdatedDateTimeEv(void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x140, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody20createdDateTimeIsSetEv(void* self) {
    return ReadGuestBoolField(self, 0x138, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody20updatedDateTimeIsSetEv(void* self) {
    return ReadGuestBoolField(self, 0x148, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody21ticketAttributesIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x98, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V121GetTicketResponseBody9getStatusEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0xbc, __func__));
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V124SubmitTicketResponseBody11getTicketIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V124SubmitTicketResponseBody13ticketIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x50, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V18Location16getGameSessionIdEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x10);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V18Location18gameSessionIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x30, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Attribute7getNameEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x10);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Attribute7getTypeEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0x30, __func__));
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Attribute8getValueEv(void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x38);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Submitter11getPlatformEv(void* self) {
    return static_cast<int>(ReadGuestField<std::uint32_t>(self, 0x1c, __func__));
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Submitter12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Submitter13platformIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x20, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi11Matchmaking2V19Submitter14accountIdIsSetEv(void* self) {
    return ReadGuestField<std::uint8_t>(self, 0x18, __func__);
}

struct CloudParameterLayout {
    std::size_t size;
    std::span<const std::size_t> strings;
};

static constexpr std::size_t DownloadStrings[] = {0x00, 0x30, 0x58, 0x80};
static constexpr std::size_t MultiSlotStrings[] = {0x00, 0x20, 0x40};
static constexpr CloudParameterLayout DownloadLayout{0xb0, DownloadStrings};
static constexpr CloudParameterLayout SlotStatusLayout{0x98, MultiSlotStrings};
static constexpr CloudParameterLayout SlotDeleteLayout{0x88, MultiSlotStrings};

static void DestroyCloudParameterData(void* data, const CloudParameterLayout& layout) {
    for (auto offset : layout.strings) DestroyCommonString(CommonStringAt(data, offset));
    std::free(data);
}

static int InitializeCloudParameter(void* self, const std::uint64_t* context, const CloudParameterLayout& layout,
                                   std::span<const char* const> arguments) {
    if (!context) return ParameterInvalidArgument;
    if (!ReadGuestObject<std::uint64_t>(context, __func__)) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* data = AllocateParameterImplementation(layout.size);
    if (!data) return ParameterOutOfMemory;
    auto rollback = MakeRollback([data, &layout] { DestroyCloudParameterData(data, layout); });
    auto* libContext = const_cast<std::uint64_t*>(context);
    for (auto offset : layout.strings) ConstructCommonString(CommonStringAt(data, offset), libContext);
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        const int status = AssignCommonString(CommonStringAt(data, layout.strings[i]), arguments[i]);
        if (status != 0) {
            return status;
        }
    }
    std::memcpy(static_cast<std::uint8_t*>(data) + layout.size - sizeof(libContext), &libContext, sizeof(libContext));
    parameter.implementation = data;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

static int TerminateCloudParameter(void* self, const CloudParameterLayout& layout) {
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (!parameter.implementation) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* const implementation = const_cast<void*>(parameter.implementation);
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    DestroyCloudParameterData(implementation, layout);
    return 0;
}

static std::uint8_t* CloudParameterData(void* self) {
    return static_cast<std::uint8_t*>(const_cast<void*>(ReadGuestObject<ParameterObject>(self, __func__).implementation));
}

static int SetCloudString(void* self, const char* text, std::size_t offset, std::size_t flag = 0) {
    auto* data = CloudParameterData(self);
    if (!data) return ParameterNotInitialized;
    const int status = AssignCommonString(CommonStringAt(data, offset), text);
    if (status == 0 && flag) data[flag] = 1;
    return status;
}

static void SetCloudInteger(void* self, std::uint32_t value, std::size_t offset, std::size_t flag = 0) {
    auto* data = CloudParameterData(self);
    if (!data) return;
    std::memcpy(data + offset, &value, sizeof(value));
    if (flag) data[flag] = 1;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData10setifMatchEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x80, 0xa0);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData12setaccountIdEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x0);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData8setrangeEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x58, 0x78);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData9setslotIdEi(void* self, int value) {
    SetCloudInteger(self, value, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData10initializeEPNS1_6Common10LibContextEPKci(void* self, const std::uint64_t* context, const char* accountId, int slotId) {
    const char* arguments[] = {accountId};
    const int result = InitializeCloudParameter(self, context, DownloadLayout, arguments);
    if (result == 0) SetCloudInteger(self, slotId, 0x20);
    return result;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData9terminateEv(void* self) {
    return TerminateCloudParameter(self, DownloadLayout);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadDataC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadDataD1Ev(void* self) {
    (void)self;
    return 0;
}

// The module keeps the mspace behind a LibContext, which is a single pointer to a
// per-context arena. Objects allocated by the library are released through that arena.
struct LibContextState {
    std::uint64_t magic;
    void* mspace;
    void* mapping;
    std::uint64_t mappingSize;
    void* context;
    std::uint32_t operations;
    std::uint64_t generation;
    bool terminated;
    bool released;
    bool destroyed;
};

static constexpr std::uint64_t LibContextMagic = 0x4e50434c49424354ULL;
static std::mutex g_libContextGuard;
static std::condition_variable_any g_libContextDestroyed;
static std::vector<LibContextState*> g_libContextStates;
static std::vector<std::unique_ptr<LibContextState>> g_libContextOwned;

struct ArenaVectorBodyRecord {
    LibContextState* state;
    std::int32_t elementKind;
};

static std::unordered_map<const void*, ArenaVectorBodyRecord> g_arenaVectorBodies;
static std::uint64_t g_nextArenaGeneration = 1;
static std::size_t g_pendingArenaUnmaps = 0;

struct ReleasedArenaRange {
    std::uintptr_t base;
    std::size_t size;
    std::uint64_t generation;
    void* context;
};

static std::vector<ReleasedArenaRange> g_releasedArenaRanges;

static bool ArenaAddressInside(const std::uintptr_t address, const void* base, const std::size_t size) {
    if (base == nullptr || size == 0) return false;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(base);
    if (start > std::numeric_limits<std::uintptr_t>::max() - size) return false;
    return address >= start && address - start < size;
}

static bool ArenaRangeOverlaps(const ReleasedArenaRange& range, const void* mapping, const std::size_t size) {
    if (mapping == nullptr || size == 0) return false;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(mapping);
    if (start > std::numeric_limits<std::uintptr_t>::max() - size) return false;
    const std::uintptr_t end = start + size;
    return start < range.base + range.size && range.base < end;
}

static void RecordReleasedArenaLocked(void* mapping, const std::uint64_t size,
                                      const std::uint64_t generation, void* context) {
    if (mapping == nullptr || size == 0) return;
    const std::size_t length = static_cast<std::size_t>(size);
    for (auto it = g_releasedArenaRanges.begin(); it != g_releasedArenaRanges.end();) {
        if (it->context == context && ArenaRangeOverlaps(*it, mapping, length)) it = g_releasedArenaRanges.erase(it);
        else ++it;
    }
    try {
        g_releasedArenaRanges.push_back(ReleasedArenaRange{
            reinterpret_cast<std::uintptr_t>(mapping), length, generation, context});
    } catch (...) {
    }
}

static bool ReleasedArenaForContextLocked(void* context, const void* object) {
    if (context == nullptr || object == nullptr) return false;
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(object);
    for (const ReleasedArenaRange& range : g_releasedArenaRanges) {
        if (range.context != context) continue;
        if (ArenaAddressInside(address, reinterpret_cast<const void*>(range.base), range.size)) return true;
    }
    return false;
}

static bool ReleasedArenaAddressLocked(const void* object) {
    if (object == nullptr) return false;
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(object);
    for (const ReleasedArenaRange& range : g_releasedArenaRanges) {
        if (ArenaAddressInside(address, reinterpret_cast<const void*>(range.base), range.size)) return true;
    }
    return false;
}

static bool PendingArenaUnmapLocked(const void* object) {
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(object);
    for (const std::unique_ptr<LibContextState>& owned : g_libContextOwned) {
        const LibContextState* state = owned.get();
        if (state->magic != LibContextMagic || !state->destroyed || state->mapping == nullptr) continue;
        if (ArenaAddressInside(address, state->mapping, state->mappingSize)) return true;
    }
    return false;
}

static bool ReleasedArenaDeadLocked(const void* object) {
    if (object == nullptr) return false;
    if (g_pendingArenaUnmaps != 0 && PendingArenaUnmapLocked(object)) return true;
    if (!ReleasedArenaAddressLocked(object)) return false;
    VirtualQueryInfo info{};
    return sceKernelVirtualQuery(object, 0, &info, sizeof(info)) != 0;
}

static bool RetiredArenaBodyAddressReusedLocked(const void* object) {
    if (object == nullptr) return false;
    if (PendingArenaUnmapLocked(object)) return false;
    VirtualQueryInfo info{};
    return sceKernelVirtualQuery(object, 0, &info, sizeof(info)) == 0;
}

static LibContextState* ArenaOwnerLocked(const void* object) {
    if (object == nullptr) return nullptr;
    const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(object);
    LibContextState* owner = nullptr;
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->destroyed || state->mapping == nullptr) continue;
        if (!ArenaAddressInside(address, state->mapping, state->mappingSize)) continue;
        if (owner == nullptr || state->generation > owner->generation) owner = state;
    }
    return owner;
}

static void ReleaseLibContextArena(LibContextState* state) {
    if (state == nullptr) return;
    if (state->mspace != nullptr) {
        void* mspace = state->mspace;
        state->mspace = nullptr;
        sceLibcMspaceDestroy_nid_postfix(mspace);
    }
    if (state->mapping != nullptr && state->mappingSize != 0) {
        void* const mapping = state->mapping;
        const std::uint64_t mappingSize = state->mappingSize;
        const int result = sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping),
                                           static_cast<std::size_t>(mappingSize));
        if (result == 0) {
            state->mapping = nullptr;
            state->mappingSize = 0;
            RecordReleasedArenaLocked(mapping, mappingSize, state->generation, state->context);
        }
    }
}

static LibContextState* FindLibContextLocked(void* libContext) {
    if (libContext == nullptr) return nullptr;
    void* stored = nullptr;
    {
        const ErrnoGuard savedErrno;
        if (!GuestCopyIn_nid_no_patch(&stored, libContext, sizeof(stored))) return nullptr;
    }
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->context != libContext) continue;
        if (state->terminated || state == stored) return state;
    }
    return nullptr;
}

static LibContextState* FindLiveLibContextLocked(void* libContext) {
    if (libContext == nullptr) return nullptr;
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->context != libContext) continue;
        if (!state->terminated && !state->destroyed) return state;
    }
    return nullptr;
}

static LibContextState* AcquireLibContextLocked(void* libContext) {
    LibContextState* state = FindLibContextLocked(libContext);
    if (state != nullptr) ++state->operations;
    return state;
}

static LibContextState* AcquireLibContext(void* libContext) {
    std::lock_guard<std::mutex> lock(g_libContextGuard);
    return AcquireLibContextLocked(libContext);
}

static LibContextState* AcquireWritableLibContext(void* libContext) {
    std::lock_guard<std::mutex> lock(g_libContextGuard);
    LibContextState* state = FindLibContextLocked(libContext);
    if (state == nullptr || state->terminated || state->destroyed) return nullptr;
    ++state->operations;
    return state;
}

static void DetachLibContextLocked(LibContextState* state) {
    for (auto it = g_libContextStates.begin(); it != g_libContextStates.end(); ++it) {
        if (*it == state) {
            g_libContextStates.erase(it);
            return;
        }
    }
}

static std::unique_ptr<LibContextState> TakeLibContextOwnedLocked(LibContextState* state) {
    for (auto it = g_libContextOwned.begin(); it != g_libContextOwned.end(); ++it) {
        if (it->get() != state) continue;
        std::unique_ptr<LibContextState> owned = std::move(*it);
        g_libContextOwned.erase(it);
        return owned;
    }
    return nullptr;
}

static LibContextState* FindStateByGenerationLocked(const std::uint64_t generation) {
    if (generation == 0) return nullptr;
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->destroyed) continue;
        if (state->generation == generation) return state;
    }
    return nullptr;
}

static bool StateContainsObjectLocked(const LibContextState* state, const void* object) {
    if (state == nullptr || object == nullptr) return false;
    return ArenaAddressInside(reinterpret_cast<std::uintptr_t>(object), state->mapping, state->mappingSize);
}

static bool LibContextDrainPendingLocked(void* libContext) {
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->context != libContext) continue;
        if (state->terminated && !state->destroyed) return true;
    }
    return false;
}

struct ArenaVectorContents {
    std::vector<IntrusivePtr> pointers;
    std::vector<CommonString> strings;
    LibContextState* pending = nullptr;
};

static bool SnapshotArenaVectorBodiesLocked(LibContextState* state, ArenaVectorContents* contents);
static void ReleaseDeferredArena(LibContextState* state);
static void ResetString(CommonString* self);

static void ReleaseArenaVectorContents(ArenaVectorContents& contents) {
    for (IntrusivePtr& element : contents.pointers) ReleaseIntrusivePtr(&element, 0x00, nullptr);
    for (CommonString& element : contents.strings) ResetString(&element);
    if (contents.pending != nullptr) ReleaseDeferredArena(contents.pending);
    contents.pending = nullptr;
}

static void DestroyLibContextLocked(LibContextState* state, ArenaVectorContents* contents) {
    state->destroyed = true;
    DetachLibContextLocked(state);
    g_libContextDestroyed.notify_all();
    if (contents != nullptr && !SnapshotArenaVectorBodiesLocked(state, contents)) {
        ++g_pendingArenaUnmaps;
        contents->pending = state;
        return;
    }
    std::unique_ptr<LibContextState> owned = TakeLibContextOwnedLocked(state);
    ReleaseLibContextArena(state);
}

static void ReleaseLibContext(LibContextState* state) {
    ArenaVectorContents contents;
    {
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        --state->operations;
        if (state->operations == 0 && state->released && !state->destroyed) DestroyLibContextLocked(state, &contents);
    }
    ReleaseArenaVectorContents(contents);
}

struct LibContextOperation {
    LibContextState* state = nullptr;
    LibContextOperation() = default;
    LibContextOperation(const LibContextOperation&) = delete;
    LibContextOperation& operator=(const LibContextOperation&) = delete;
    ~LibContextOperation() { Reset(); }

    void Reset() {
        if (state == nullptr) return;
        LibContextState* held = state;
        state = nullptr;
        ReleaseLibContext(held);
    }

    void Hold(void* libContext, const char* message) {
        if (state != nullptr || libContext == nullptr) return;
        state = AcquireWritableLibContext(libContext);
        if (state == nullptr) throw std::runtime_error(message);
    }

    bool HoldArenaBody(const void* body, std::int32_t* elementKind, const char* message) {
        if (body == nullptr) return false;
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        const auto found = g_arenaVectorBodies.find(body);
        if (found == g_arenaVectorBodies.end()) return false;
        *elementKind = found->second.elementKind;
        LibContextState* held = found->second.state;
        if (held == nullptr && RetiredArenaBodyAddressReusedLocked(body)) {
            g_arenaVectorBodies.erase(found);
            return false;
        }
        if (held == nullptr || held->magic != LibContextMagic || held->terminated || held->destroyed)
            throw std::runtime_error(message);
        if (state == nullptr) {
            ++held->operations;
            state = held;
        }
        return true;
    }
};

struct LibContextArenaReferences {
    std::vector<LibContextState*> states;

    LibContextArenaReferences() = default;
    LibContextArenaReferences(const LibContextArenaReferences&) = delete;
    LibContextArenaReferences& operator=(const LibContextArenaReferences&) = delete;
    ~LibContextArenaReferences() { Reset(); }

    void Reset() {
        std::vector<LibContextState*> held = std::move(states);
        states.clear();
        for (LibContextState* state : held) ReleaseLibContext(state);
    }

    bool Contains(const LibContextState* state) const {
        for (const LibContextState* held : states) {
            if (held == state) return true;
        }
        return false;
    }

    void AddAcquired(LibContextState* state) {
        if (state == nullptr) return;
        if (Contains(state)) {
            ReleaseLibContext(state);
            return;
        }
        try {
            states.push_back(state);
        } catch (...) {
            ReleaseLibContext(state);
            throw;
        }
    }

    void TryHold(void* libContext, const void* data) { TryHoldDistinct(nullptr, libContext, data); }

    bool HoldArenaBody(const void* body, std::int32_t* elementKind, const char* message) {
        if (body == nullptr) return false;
        states.reserve(states.size() + 1);
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        const auto found = g_arenaVectorBodies.find(body);
        if (found == g_arenaVectorBodies.end()) return false;
        *elementKind = found->second.elementKind;
        LibContextState* held = found->second.state;
        if (held == nullptr && RetiredArenaBodyAddressReusedLocked(body)) {
            g_arenaVectorBodies.erase(found);
            return false;
        }
        if (held == nullptr || held->magic != LibContextMagic || held->destroyed) throw std::runtime_error(message);
        if (Contains(held)) return true;
        ++held->operations;
        states.push_back(held);
        return true;
    }

    void TryHoldDistinct(const LibContextOperation* primary, void* libContext, const void* data) {
        if (libContext == nullptr) return;
        LibContextState* state = nullptr;
        {
            std::lock_guard<std::mutex> lock(g_libContextGuard);
            state = FindLibContextLocked(libContext);
            if (state == nullptr) {
                if (ReleasedArenaForContextLocked(libContext, data))
                    throw std::runtime_error("libSceNpCppWebApi reads from a released LibContext arena");
                return;
            }
            if ((primary != nullptr && primary->state == state) || Contains(state)) return;
            ++state->operations;
        }
        AddAcquired(state);
    }

    void DropDuplicate(const LibContextState* state) {
        if (state == nullptr) return;
        for (auto it = states.begin(); it != states.end(); ++it) {
            if (*it != state) continue;
            states.erase(it);
            ReleaseLibContext(const_cast<LibContextState*>(state));
            return;
        }
    }
};

static void* LibContextAllocate(void* libContext, const std::size_t size) {
    if (libContext == nullptr) return std::malloc(size);
    LibContextOperation operation;
    operation.Hold(libContext, "libSceNpCppWebApi allocates through an uninitialized or terminated LibContext");
    return sceLibcMspaceMalloc_nid_postfix(operation.state->mspace, size);
}

static void* LibContextAllocatePinned(void* libContext, const std::size_t size, LibContextOperation& operation) {
    if (libContext == nullptr) return std::malloc(size);
    operation.Hold(libContext, "libSceNpCppWebApi allocates through an uninitialized or terminated LibContext");
    return sceLibcMspaceMalloc_nid_postfix(operation.state->mspace, size);
}

static void* LibContextReallocatePinned(void* libContext, void* object, const std::size_t size, LibContextOperation& operation) {
    if (libContext == nullptr) return std::realloc(object, size);
    operation.Hold(libContext, "libSceNpCppWebApi reallocates through an uninitialized or terminated LibContext");
    return sceLibcMspaceRealloc_nid_postfix(operation.state->mspace, object, size);
}

static void LibContextDeallocate(void* libContext, void* object) {
    if (object == nullptr) return;
    if (libContext == nullptr) {
        std::free(object);
        return;
    }
    LibContextState* state = AcquireLibContext(libContext);
    if (state == nullptr) return;
    sceLibcMspaceFree_nid_postfix(state->mspace, object);
    ReleaseLibContext(state);
}

static void* AllocateContextOrHost(void* libContext, const std::size_t size, LibContextOperation& operation) {
    return LibContextAllocatePinned(libContext, size, operation);
}

static void* ReallocateContextOrHost(void* libContext, void* object, const std::size_t size, LibContextOperation& operation) {
    return LibContextReallocatePinned(libContext, object, size, operation);
}

static void DeallocateContextOrHost(void* libContext, void* object) {
    LibContextDeallocate(libContext, object);
}

static bool LibContextMspace(void* libContext, void** mspace) {
    std::lock_guard<std::mutex> lock(g_libContextGuard);
    LibContextState* state = FindLibContextLocked(libContext);
    if (state == nullptr) return false;
    *mspace = state->mspace;
    return true;
}

void* NpCppWebApiContextAllocate(void* libContext, std::size_t size) {
    return LibContextAllocate(libContext, size);
}

void NpCppWebApiContextDeallocate(void* libContext, void* object) {
    LibContextDeallocate(libContext, object);
}

void* NpCppWebApiContextMspace(void* libContext) {
    void* mspace = nullptr;
    return LibContextMspace(libContext, &mspace) ? mspace : nullptr;
}

void* NpCppWebApiContextReference(void* libContext) {
    return AcquireLibContext(libContext);
}

void NpCppWebApiContextDereference(void* reference) {
    if (reference != nullptr) ReleaseLibContext(static_cast<LibContextState*>(reference));
}

static std::atomic<void (*)()> g_stringCopyStartForTests{nullptr};

extern "C" void NpCppWebApiSetStringCopyStartForTests_nid_no_patch(void (*hook)()) noexcept {
    g_stringCopyStartForTests.store(hook, std::memory_order_release);
}

static std::atomic<void (*)()> g_intrusivePtrReleasePauseForTests{nullptr};

extern "C" void NpCppWebApiSetIntrusivePtrReleasePauseForTests_nid_no_patch(void (*hook)()) noexcept {
    g_intrusivePtrReleasePauseForTests.store(hook, std::memory_order_release);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V129SetDataInfoRequestBodyFactory6createEPNS1_6Common10LibContextEPvmPNS5_12IntrusivePtrINS3_22SetDataInfoRequestBodyEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi10uploadDataEiRKNS4_21ParameterToUploadDataERNS1_6Common19UpStreamTransactionINS8_12IntrusivePtrINS3_22UploadDataResponseBodyEEENSA_INS4_25UploadDataResponseHeadersEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi10uploadDataEiRKNS4_42ParameterWithBinaryRequestBodyToUploadDataERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_22UploadDataResponseBodyEEENSA_INS4_25UploadDataResponseHeadersEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi11setDataInfoEiRKNS4_22ParameterToSetDataInfoERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS4_26SetDataInfoResponseHeadersEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi12downloadDataEiRKNS4_23ParameterToDownloadDataERNS1_6Common11TransactionINS8_12IntrusivePtrINS8_6BinaryEEENSA_INS4_27DownloadDataResponseHeadersEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadData10initializeEPNS1_6Common10LibContextEPKci(void* self, const std::uint64_t* context, const char* text, int value) {
    (void)value;
    return InitializeParameter(self, context, text != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadData21setxPsnNpServiceLabelEj(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadData22setxPsnAtomicOperationENS5_19XPsnAtomicOperationE(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadData9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadDataC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21ParameterToUploadDataD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi21deleteMultiDataByUserEiRKNS4_32ParameterToDeleteMultiDataByUserERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfo10initializeEPNS1_6Common10LibContextEPKciNS6_12IntrusivePtrINS3_22SetDataInfoRequestBodyEEE(void* self, const std::uint64_t* context, const char* text, int value, const IntrusivePtr* body) {
    (void)value;
    return InitializeParameterWithBody(self, context, text != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfo22setxPsnAtomicOperationENS5_19XPsnAtomicOperationE(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfo24setxPsnAtomicOperationIdEPKc(void* self, const char* text) {
    return SetParameterText(self, text);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfo9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfoC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi22ParameterToSetDataInfoD1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData17setnpServiceLabelEj(void* self, std::uint32_t value) {
    SetCloudInteger(self, value, 0x24, 0x28);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUser10setslotIdsEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x0);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUser12setaccountIdEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUser10initializeEPNS1_6Common10LibContextEPKcSA_(void* self, const std::uint64_t* context, const char* slotIds, const char* accountId) {
    const char* arguments[] = {slotIds, accountId};
    return InitializeCloudParameter(self, context, SlotDeleteLayout, arguments);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUser17setnpServiceLabelEj(void* self, std::uint32_t value) {
    SetCloudInteger(self, value, 0x74, 0x78);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUser9terminateEv(void* self) {
    return TerminateCloudParameter(self, SlotDeleteLayout);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUserC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi32ParameterToDeleteMultiDataByUserD1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser17setnpServiceLabelEj(void* self, std::uint32_t value) {
    SetCloudInteger(self, value, 0x84, 0x88);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi42ParameterWithBinaryRequestBodyToUploadData10initializeEPNS1_6Common10LibContextEPKci(void* self, const std::uint64_t* context, const char* text, int value) {
    (void)value;
    return InitializeParameter(self, context, text != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi42ParameterWithBinaryRequestBodyToUploadData14setRequestBodyEPKhm(void* self, const void* data, std::size_t size) {
    if (ReadGuestObject<ParameterObject>(self, __func__).implementation == nullptr) return ParameterNotInitialized;
    if (data == nullptr && size != 0) return ParameterInvalidArgument;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi42ParameterWithBinaryRequestBodyToUploadData9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi42ParameterWithBinaryRequestBodyToUploadDataC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi42ParameterWithBinaryRequestBodyToUploadDataD1Ev(void* self) {
    (void)self;
    return 0;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus22getLastUpdatedDateTimeEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x40, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus7getInfoEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x20;
}

const char* APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi25UploadDataResponseHeaders24getXPsnAtomicOperationIdEv(const void* self) {
    const char* value = ReadGuestField<const char*>(self, 0x10, __func__);
    return value != nullptr ? value : "";
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi25UploadDataResponseHeaders24hasXPsnAtomicOperationIdEv(const void* self) {
    const void* header = ReadGuestField<const void*>(self, 0x10, __func__);
    return header != nullptr && ReadGuestBoolField(header, 0x20, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common10InitParamsC1Ev(void* self) {
    ZeroGuestBytes(self, 0x24, __func__);
    WriteGuestField<std::int32_t>(self, 0x10, 0x2bc, __func__);
    WriteGuestField<std::uint64_t>(self, 0x18, 0x8000, __func__);
    WriteGuestField<std::int32_t>(self, 0x20, 0x80000, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common10InitParamsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common10LibContextC1Ev(uint64_t* self) {
    const std::uint64_t zero = 0;
    WriteGuestObject(self, zero, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common10initializeERKNS2_10InitParamsERNS2_10LibContextE(const void* params, uint64_t* context) {
    if (context == nullptr) return LibContextInvalidArgument;
    GuestRequireWritable(context, sizeof(*context), __func__);
    std::unique_lock<std::mutex> lock(g_libContextGuard);
    LibContextState* existing = FindLibContextLocked(context);
    if (existing != nullptr && !existing->terminated) return LibContextAlreadyInitialized;
    if (params == nullptr) return LibContextInvalidArgument;

    const auto mode = ReadGuestField<std::uint64_t>(params, 0, __func__);
    const auto arenaSize = ReadGuestField<std::int32_t>(params, 0x20, __func__);
    if (mode > 1) return LibContextUnsupported;
    if (arenaSize <= 0) return LibContextOutOfMemory;

    if (existing != nullptr) {
        g_libContextDestroyed.wait(lock, [context] { return !LibContextDrainPendingLocked(context); });
        if (FindLiveLibContextLocked(context) != nullptr) return LibContextAlreadyInitialized;
    }

    auto owned = std::make_unique<LibContextState>();
    owned->magic = LibContextMagic;
    owned->generation = g_nextArenaGeneration++;
    constexpr const char* Name = "SceNpCppCallbackWorker";
    void* mapping = nullptr;
    const int mapResult = sceKernelMapNamedFlexibleMemory(
        &mapping, static_cast<std::size_t>(arenaSize), 2, 0, Name);
    if (mapResult < 0) return mapResult;

    void* mspace = sceLibcMspaceCreate_nid_postfix(Name, mapping, static_cast<std::size_t>(arenaSize), 0);
    if (mspace == nullptr) {
        sceKernelMunmap(reinterpret_cast<std::uint64_t>(mapping), static_cast<std::size_t>(arenaSize));
        return LibContextOutOfMemory;
    }

    LibContextState* state = owned.get();
    state->mspace = mspace;
    state->mapping = mapping;
    state->mappingSize = static_cast<std::uint64_t>(arenaSize);
    state->context = context;
    bool pushedOwned = false;
    bool pushedState = false;
    auto rollback = MakeRollback([&] {
        if (pushedState) g_libContextStates.pop_back();
        state->destroyed = true;
        ReleaseLibContextArena(state);
        if (pushedOwned) TakeLibContextOwnedLocked(state);
    });
    g_libContextOwned.push_back(std::move(owned));
    pushedOwned = true;
    g_libContextStates.push_back(state);
    pushedState = true;
    const auto stateValue = reinterpret_cast<std::uint64_t>(state);
    WriteGuestObject(context, stateValue, __func__);
    rollback.Dismiss();
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

static_assert(sizeof(IntrusivePtr) == 0x18);


static void APS5_VABI DestroyString(void* object);
static void APS5_VABI DestroyVectorBody(void* object);
static std::atomic_ref<std::int32_t> ReferenceCount(void* object, const std::size_t offset) {
    return std::atomic_ref<std::int32_t>(*reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(object) + offset));
}

struct VectorHandleRegistration {
    IntrusivePtr value;
    bool hostBody;
    void* allocationContext;
    std::uint64_t generation;
};

static std::mutex VectorHandlesMutex;
static std::unordered_map<const void*, VectorHandleRegistration> VectorHandles;
static std::unordered_map<const void*, std::unordered_set<const void*>> VectorHandleOwners;

static bool VectorReferenceOffset(const std::size_t offset) {
    return offset == VectorReferenceCountOffset || offset == StringVectorReferenceCountOffset || offset == ScalarVectorReferenceCountOffset;
}

static bool TaggedVectorObject(const void* object) {
    if (object == nullptr) return false;
    std::uint64_t tag = 0;
    const ErrnoGuard savedErrno;
    if (!GuestCopyIn_nid_no_patch(&tag, object, sizeof(tag))) return false;
    return tag == VectorBodyMagic;
}

static void ForgetVectorHandleLocked(const void* self) {
    const auto found = VectorHandles.find(self);
    if (found == VectorHandles.end()) return;
    const auto owners = VectorHandleOwners.find(found->second.value.object);
    if (owners != VectorHandleOwners.end()) {
        owners->second.erase(self);
        if (owners->second.empty()) VectorHandleOwners.erase(owners);
    }
    VectorHandles.erase(found);
}

static void ForgetVectorHandle(const void* self) {
    std::lock_guard lock(VectorHandlesMutex);
    ForgetVectorHandleLocked(self);
}

static void ForgetVectorObject(const void* object, const std::uint64_t generation) {
    std::lock_guard lock(VectorHandlesMutex);
    const auto owners = VectorHandleOwners.find(object);
    if (owners == VectorHandleOwners.end()) return;
    for (auto handle = owners->second.begin(); handle != owners->second.end();) {
        const auto found = VectorHandles.find(*handle);
        if (found != VectorHandles.end() && found->second.generation != generation) {
            ++handle;
            continue;
        }
        if (found != VectorHandles.end()) VectorHandles.erase(found);
        handle = owners->second.erase(handle);
    }
    if (owners->second.empty()) VectorHandleOwners.erase(owners);
}

static bool SameVectorHandle(const IntrusivePtr& left, const IntrusivePtr& right) {
    return left.object == right.object && left.deleter == right.deleter && left.libContext == right.libContext;
}

static std::uint64_t ResolveHandleGeneration(const void* object, void* allocationContext) {
    if (object == nullptr) return 0;
    std::lock_guard<std::mutex> lock(g_libContextGuard);
    if (allocationContext != nullptr) {
        LibContextState* preferred = FindLiveLibContextLocked(allocationContext);
        if (preferred != nullptr && StateContainsObjectLocked(preferred, object)) return preferred->generation;
    }
    for (LibContextState* state : g_libContextStates) {
        if (state->magic != LibContextMagic || state->destroyed) continue;
        if (StateContainsObjectLocked(state, object)) return state->generation;
    }
    return 0;
}

static void RememberVectorHandle(const IntrusivePtr* self) {
    const bool tagged = TaggedVectorObject(self->object);
    void* allocationContext = self->libContext;
    if (tagged) {
        std::memcpy(&allocationContext, static_cast<const std::uint8_t*>(self->object) + 0x08, sizeof(allocationContext));
    }
    const std::uint64_t generation = ResolveHandleGeneration(self->object, allocationContext);
    std::lock_guard lock(VectorHandlesMutex);
    const auto found = VectorHandles.find(self);
    if (found != VectorHandles.end() && SameVectorHandle(found->second.value, *self) &&
        found->second.hostBody == tagged && found->second.allocationContext == allocationContext &&
        found->second.generation == generation) return;
    ForgetVectorHandleLocked(self);
    if (self->object == nullptr) return;
    auto owners = VectorHandleOwners.end();
    try {
        owners = VectorHandleOwners.try_emplace(self->object).first;
        owners->second.insert(self);
        try {
            VectorHandles.emplace(self, VectorHandleRegistration{*self, tagged, allocationContext, generation});
        } catch (...) {
            owners->second.erase(self);
            throw;
        }
    } catch (...) {
        if (owners != VectorHandleOwners.end() && owners->second.empty()) VectorHandleOwners.erase(owners);
        throw;
    }
}

static void RememberVectorHandleValue(const IntrusivePtr* self, const IntrusivePtr& handle) {
    if (self == nullptr) return;
    const bool tagged = TaggedVectorObject(handle.object);
    void* allocationContext = handle.libContext;
    if (tagged) {
        std::memcpy(&allocationContext, static_cast<const std::uint8_t*>(handle.object) + 0x08, sizeof(allocationContext));
    }
    const std::uint64_t generation = ResolveHandleGeneration(handle.object, allocationContext);
    std::lock_guard lock(VectorHandlesMutex);
    const auto found = VectorHandles.find(self);
    if (found != VectorHandles.end() && SameVectorHandle(found->second.value, handle) &&
        found->second.hostBody == tagged && found->second.allocationContext == allocationContext &&
        found->second.generation == generation) return;
    ForgetVectorHandleLocked(self);
    if (handle.object == nullptr) return;
    auto owners = VectorHandleOwners.end();
    try {
        owners = VectorHandleOwners.try_emplace(handle.object).first;
        owners->second.insert(self);
        try {
            VectorHandles.emplace(self, VectorHandleRegistration{handle, tagged, allocationContext, generation});
        } catch (...) {
            owners->second.erase(self);
            throw;
        }
    } catch (...) {
        if (owners != VectorHandleOwners.end() && owners->second.empty()) VectorHandleOwners.erase(owners);
        throw;
    }
}

static bool TakeVectorHandleGeneration(const IntrusivePtr* self, std::uint64_t* generation) {
    std::lock_guard lock(VectorHandlesMutex);
    const auto found = VectorHandles.find(self);
    if (found == VectorHandles.end()) return false;
    const bool match = SameVectorHandle(found->second.value, *self);
    *generation = match ? found->second.generation : 0;
    ForgetVectorHandleLocked(self);
    return match;
}

static std::size_t IntrusiveReferenceOffset(const IntrusivePtr& handle, const std::size_t requested) {
    return VectorReferenceOffset(requested) && TaggedVectorObject(handle.object) ? VectorReferenceCountOffset : requested;
}

static void DestroyIntrusivePtrObject(const IntrusivePtr& handle, IntrusivePtrDestroy destroy) {
    if (handle.deleter != nullptr) {
        handle.deleter(handle.object);
    } else if (TaggedVectorObject(handle.object)) {
        DestroyVectorBody(handle.object);
    } else if (auto* state = AcquireLibContext(handle.libContext); state != nullptr) {
        if (destroy != nullptr) destroy(handle.object);
        sceLibcMspaceFree_nid_postfix(state->mspace, handle.object);
        ReleaseLibContext(state);
    }
}

static void CopyIntrusivePtr(IntrusivePtr* self, const IntrusivePtr* source, const std::size_t referenceCountOffset,
                             const bool track = true) {
    *self = *source;
    if (track) {
        try {
            RememberVectorHandle(self);
        } catch (const std::bad_alloc&) {
        }
    }
    if (self->object) ReferenceCount(self->object, IntrusiveReferenceOffset(*self, referenceCountOffset)).fetch_add(1);
}

static void ReleaseHeldIntrusivePtr(IntrusivePtr* self, const std::size_t referenceCountOffset,
                                    IntrusivePtrDestroy destroy, LibContextState* held) {
    if (ReferenceCount(self->object, IntrusiveReferenceOffset(*self, referenceCountOffset)).fetch_sub(1) != 1) return;
    if (self->deleter != nullptr) {
        self->deleter(self->object);
    } else if (TaggedVectorObject(self->object)) {
        DestroyVectorBody(self->object);
    } else {
        LibContextState* state = held;
        if (state == nullptr) state = AcquireLibContext(self->libContext);
        if (state != nullptr) {
            if (destroy != nullptr) destroy(self->object);
            sceLibcMspaceFree_nid_postfix(state->mspace, self->object);
            if (state != held) ReleaseLibContext(state);
        }
    }
}

static void ReleaseIntrusivePtr(IntrusivePtr* self, const std::size_t referenceCountOffset,
                                const char* function, IntrusivePtrDestroy destroy) {
    (void)function;
    std::uint64_t generation = 0;
    const bool registered = TakeVectorHandleGeneration(self, &generation);
    if (!self->object) return;
    LibContextState* held = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        if (registered) {
            if (generation != 0) {
                held = FindStateByGenerationLocked(generation);
                if (held == nullptr) {
                    self->object = nullptr;
                    self->deleter = nullptr;
                    return;
                }
                ++held->operations;
            }
        } else {
            held = ArenaOwnerLocked(self->object);
            if (held != nullptr) {
                ++held->operations;
            } else if (ReleasedArenaDeadLocked(self->object)) {
                self->object = nullptr;
                self->deleter = nullptr;
                return;
            }
        }
    }
    if (const auto hook = g_intrusivePtrReleasePauseForTests.load(std::memory_order_acquire)) hook();
    ReleaseHeldIntrusivePtr(self, referenceCountOffset, destroy, held);
    if (held != nullptr) ReleaseLibContext(held);
}

static void AssignIntrusivePtr(IntrusivePtr* self, const IntrusivePtr* source, const std::size_t referenceCountOffset,
                               const char* function, IntrusivePtrDestroy destroy = nullptr) {
    const auto selfValue = ReadGuestObject<IntrusivePtr>(self, function);
    const auto sourceValue = ReadGuestObject<IntrusivePtr>(source, function);
    if (selfValue.object == sourceValue.object) return;
    GuestRequireWritable(self, sizeof(IntrusivePtr), function);
    const std::size_t oldRefOffset = selfValue.object != nullptr ? IntrusiveReferenceOffset(selfValue, referenceCountOffset) : 0;
    const std::size_t newRefOffset = sourceValue.object != nullptr ? IntrusiveReferenceOffset(sourceValue, referenceCountOffset) : 0;
    if (selfValue.object != nullptr) (void)GuestAtomicTarget(selfValue.object, oldRefOffset, function);
    bool acquired = false;
    bool oldDecremented = false;
    bool oldDestroyed = false;
    bool registrationAttempted = false;
    auto rollback = MakeRollback([&] {
        if (oldDecremented) {
            try {
                GuestAtomicAddRef(selfValue.object, oldRefOffset, function);
            } catch (...) {
            }
        }
        if (registrationAttempted) {
            try {
                if (oldDestroyed) {
                    ForgetVectorHandle(self);
                } else {
                    RememberVectorHandleValue(self, selfValue);
                }
            } catch (...) {
            }
        }
        if (acquired) {
            try {
                GuestAtomicSubRef(sourceValue.object, newRefOffset, function);
            } catch (...) {
            }
        }
    });
    if (sourceValue.object != nullptr) {
        GuestAtomicAddRef(sourceValue.object, newRefOffset, function);
        acquired = true;
    }
    if (VectorReferenceOffset(referenceCountOffset)) {
        registrationAttempted = true;
        RememberVectorHandleValue(self, sourceValue);
    }
    std::int32_t oldCount = 0;
    if (selfValue.object != nullptr) {
        oldCount = GuestAtomicSubRef(selfValue.object, oldRefOffset, function);
        oldDecremented = true;
    }
    if (oldCount == 1) {
        DestroyIntrusivePtrObject(selfValue, destroy);
        oldDecremented = false;
        oldDestroyed = true;
    }
    WriteGuestObject(self, sourceValue, function);
    rollback.Dismiss();
}

static void ResetIntrusivePtrObject(IntrusivePtr* self, void* object, const std::size_t referenceCountOffset,
                                    const char* function) {
    const auto current = ReadGuestObject<IntrusivePtr>(self, function);
    if (current.object == object) return;
    GuestRequireWritable(self, sizeof(IntrusivePtr), function);
    const std::size_t oldRefOffset = current.object != nullptr ? IntrusiveReferenceOffset(current, referenceCountOffset) : 0;
    const std::size_t newRefOffset = object != nullptr ? IntrusiveReferenceOffset(IntrusivePtr{object, nullptr, current.libContext}, referenceCountOffset) : 0;
    if (current.object != nullptr) (void)GuestAtomicTarget(current.object, oldRefOffset, function);
    bool acquired = false;
    bool oldDecremented = false;
    auto rollback = MakeRollback([&] {
        if (oldDecremented) {
            try {
                GuestAtomicAddRef(current.object, oldRefOffset, function);
            } catch (...) {
            }
        }
        if (acquired) {
            try {
                GuestAtomicSubRef(object, newRefOffset, function);
            } catch (...) {
            }
        }
    });
    if (object != nullptr) {
        GuestAtomicAddRef(object, newRefOffset, function);
        acquired = true;
    }
    std::int32_t oldCount = 0;
    if (current.object != nullptr) {
        oldCount = GuestAtomicSubRef(current.object, oldRefOffset, function);
        oldDecremented = true;
    }
    if (oldCount == 1) {
        DestroyIntrusivePtrObject(current, nullptr);
        oldDecremented = false;
    }
    const IntrusivePtr updated{object, nullptr, current.libContext};
    WriteGuestObject(self, updated, function);
    rollback.Dismiss();
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V121GetRankingRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V121GetRankingRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V121GetRankingRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122RecordScoreRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122RecordScoreRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122RecordScoreRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V14UserEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V14UserEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V19RecordApi26RecordScoreResponseHeadersEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V19RecordApi26RecordScoreResponseHeadersEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V127RecordLargeDataResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V127RecordLargeDataResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextEm() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V127RecordLargeDataResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE8sendDataEPKvm() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V127RecordLargeDataResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V127RecordLargeDataResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V17ViewApi37GetLargeDataByObjectIdResponseHeadersEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V17ViewApi37GetLargeDataByObjectIdResponseHeadersEEEE6finishEv() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V17ViewApi37GetLargeDataByObjectIdResponseHeadersEEEE8readDataEPcm() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V17ViewApi37GetLargeDataByObjectIdResponseHeadersEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_12Leaderboards2V17ViewApi37GetLargeDataByObjectIdResponseHeadersEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE6finishEv() {
 return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE8readDataEPcm() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common21DownStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

static_assert(sizeof(CommonString) == 0x20 && offsetof(CommonString, buffer) == 0x08);
static_assert(offsetof(CommonString, bufferSize) == 0x10 && offsetof(CommonString, libContext) == 0x18);

struct CommonStringBufferPayload {
    char* buffer;
    std::uint64_t bufferSize;
};
static_assert(sizeof(CommonStringBufferPayload) == 0x10 &&
              offsetof(CommonStringBufferPayload, buffer) == 0 &&
              offsetof(CommonStringBufferPayload, bufferSize) == 8);

struct CommonStringFullPayload {
    char* buffer;
    std::uint64_t bufferSize;
    void* libContext;
};
static_assert(sizeof(CommonStringFullPayload) == 0x18 &&
              offsetof(CommonStringFullPayload, buffer) == 0 &&
              offsetof(CommonStringFullPayload, bufferSize) == 8 &&
              offsetof(CommonStringFullPayload, libContext) == 16);

static constexpr int StringInvalidArgument = static_cast<int>(0x80553503);
static constexpr int StringOutOfMemory = static_cast<int>(0x80553504);

static void ResetString(CommonString* self) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    void* destination = GuestOffsetMutable(self, offsetof(CommonString, buffer), sizeof(CommonStringBufferPayload), __func__);
    GuestRequireWritable(destination, sizeof(CommonStringBufferPayload), __func__);
    char* const oldBuffer = state.buffer;
    void* const context = state.libContext;
    const CommonStringBufferPayload payload{nullptr, 0};
    GuestCopyOutChecked(destination, &payload, sizeof(payload), __func__);
    DeallocateContextOrHost(context, oldBuffer);
}

static void APS5_VABI DestroyString(void* object) {
    ResetString(static_cast<CommonString*>(object));
}


static int AssignString(CommonString* self, const char* text) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    if (text == nullptr) return StringInvalidArgument;
    const std::size_t length = std::strlen(text) + 1;
    LibContextOperation operation;
    char* buffer = static_cast<char*>(LibContextAllocatePinned(self->libContext, length, operation));
    if (buffer == nullptr) return StringOutOfMemory;
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    std::memcpy(buffer, text, length);
    LibContextDeallocate(self->libContext, self->buffer);
    self->buffer = buffer;
    self->bufferSize = length;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(CommonString* self, void* libContext) {
    const CommonString value{0, nullptr, 0, libContext};
    WriteGuestObject(self, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringC1Ev(CommonString* self) {
    _ZN3sce2Np9CppWebApi6Common6StringC1EPNS2_10LibContextE(self, nullptr);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringD1Ev(CommonString* self) {
    ResetString(self);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringD2Ev(CommonString* self) {
    ResetString(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6String8copyFromEPKc(CommonString* self, const char* text) {
    return AssignString(self, text);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6String8copyFromERKS3_(CommonString* self, const CommonString* source) {
    const auto selfState = ReadGuestObject<CommonString>(self, __func__);
    const auto sourceState = ReadGuestObject<CommonString>(source, __func__);
    void* destination = GuestOffsetMutable(self, offsetof(CommonString, buffer),
                                           sizeof(CommonStringFullPayload), __func__);
    GuestRequireWritable(destination, sizeof(CommonStringFullPayload), __func__);
    void* const previousContext = selfState.libContext;
    void* const sourceContext = sourceState.libContext;
    LibContextArenaReferences references;
    references.TryHold(sourceContext, sourceState.buffer);
    void* const allocationContext = previousContext != nullptr ? previousContext : sourceContext;
    if (sourceState.bufferSize == 0) {
        char* const oldBuffer = selfState.buffer;
        const CommonStringFullPayload payload{nullptr, 0, allocationContext};
        GuestCopyOutChecked(destination, &payload, sizeof(payload), __func__);
        DeallocateContextOrHost(previousContext, oldBuffer);
        return 0;
    }
    if (sourceState.buffer == nullptr) return StringInvalidArgument;
    if (sourceState.bufferSize > SIZE_MAX) return StringOutOfMemory;
    const auto copySize = static_cast<std::size_t>(sourceState.bufferSize);
    GuestRequireReadable(sourceState.buffer, copySize, __func__);
    LibContextOperation operation;
    char* buffer = static_cast<char*>(LibContextAllocatePinned(allocationContext, copySize, operation));
    references.DropDuplicate(operation.state);
    if (buffer == nullptr) return StringOutOfMemory;
    auto rollback = MakeRollback([allocationContext, buffer] { LibContextDeallocate(allocationContext, buffer); });
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    GuestCopyInChecked(buffer, sourceState.buffer, copySize, __func__);
    char* const oldBuffer = selfState.buffer;
    const CommonStringFullPayload payload{buffer, sourceState.bufferSize, allocationContext};
    CommitGuestPayload(self, offsetof(CommonString, buffer), payload, rollback, __func__);
    LibContextDeallocate(previousContext, oldBuffer);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6String5clearEv(CommonString* self) {
    ResetString(self);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6String4sizeEv(const CommonString* self) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    return MeasureStoredGuestString(state, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6String6lengthEv(const CommonString* self) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    return MeasureStoredGuestString(state, __func__);
}

bool APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringeqERKS3_(const CommonString* self, const CommonString* other) {
    const auto leftState = ReadGuestObject<CommonString>(self, __func__);
    const auto rightState = ReadGuestObject<CommonString>(other, __func__);
    return CompareGuestStringsEqual(leftState.buffer, leftState.bufferSize,
                                    rightState.buffer, rightState.bufferSize, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6String10setContextEPNS2_10LibContextE(CommonString* self, void* libContext) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    void* destination = GuestOffsetMutable(self, offsetof(CommonString, buffer),
                                           sizeof(CommonStringFullPayload), __func__);
    GuestRequireWritable(destination, sizeof(CommonStringFullPayload), __func__);
    if (state.buffer == nullptr || state.libContext == libContext) {
        WriteGuestField(self, offsetof(CommonString, libContext), libContext, __func__);
        return;
    }
    void* const previousContext = state.libContext;
    char* const oldBuffer = state.buffer;
    LibContextArenaReferences references;
    references.TryHold(previousContext, oldBuffer);
    if (state.bufferSize == 0) {
        const CommonStringFullPayload payload{nullptr, 0, libContext};
        GuestCopyOutChecked(destination, &payload, sizeof(payload), __func__);
        LibContextDeallocate(previousContext, oldBuffer);
        return;
    }
    if (state.bufferSize > SIZE_MAX) throw std::bad_alloc();
    const auto copySize = static_cast<std::size_t>(state.bufferSize);
    GuestRequireReadable(oldBuffer, copySize, __func__);
    LibContextOperation operation;
    char* migrated = static_cast<char*>(LibContextAllocatePinned(libContext, copySize, operation));
    references.DropDuplicate(operation.state);
    if (migrated == nullptr) throw std::bad_alloc();
    auto rollback = MakeRollback([libContext, migrated] { LibContextDeallocate(libContext, migrated); });
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    GuestCopyInChecked(migrated, oldBuffer, copySize, __func__);
    const CommonStringFullPayload payload{migrated, state.bufferSize, libContext};
    CommitGuestPayload(self, offsetof(CommonString, buffer), payload, rollback, __func__);
    LibContextDeallocate(previousContext, oldBuffer);
}

std::int32_t APS5_VABI _ZN3sce2Np9CppWebApi6Common6String21intrusive_ptr_add_refEPS3_(CommonString* self) {
    return GuestAtomicAddRef(self, offsetof(CommonString, referenceCount), __func__);
}

std::int32_t APS5_VABI _ZN3sce2Np9CppWebApi6Common6String21intrusive_ptr_sub_refEPS3_(CommonString* self) {
    return GuestAtomicSubRef(self, offsetof(CommonString, referenceCount), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common9terminateERNS2_10LibContextE(uint64_t* context) {
    if (context == nullptr) return LibContextNotInitialized;
    GuestRequireWritable(context, sizeof(*context), __func__);
    ArenaVectorContents contents;
    {
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        LibContextState* state = FindLibContextLocked(context);
        if (state == nullptr || state->terminated) return LibContextNotInitialized;
        const std::uint64_t zero = 0;
        WriteGuestObject(context, zero, __func__);
        state->terminated = true;
        state->released = true;
        if (state->operations == 0) DestroyLibContextLocked(state, &contents);
    }
    ReleaseArenaVectorContents(contents);
    return 0;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V122GetRankingResponseBody22getLastUpdatedDateTimeEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x50, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V123RecordScoreResponseBody10getTmpRankEv(const void* self) {
    return static_cast<int>(ReadGuestField<std::int32_t>(self, 0x30, __func__));
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V123RecordScoreResponseBody16getTmpSerialRankEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x34, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody11getSortModeEv(const void* self) {
    return static_cast<int>(ReadGuestField<std::int32_t>(self, 0x6c, __func__));
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody13getEntryLimitEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x30, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody13getUpdateModeEv(const void* self) {
    return static_cast<int>(ReadGuestField<std::int32_t>(self, 0x74, __func__));
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody13sortModeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x70, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody15entryLimitIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x34, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody15updateModeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x78, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody16getMaxScoreLimitEv(const void* self) {
    return ReadGuestField<std::int64_t>(self, 0x50, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody16getMinScoreLimitEv(const void* self) {
    return ReadGuestField<std::int64_t>(self, 0x60, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody18maxScoreLimitIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x58, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody18minScoreLimitIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x68, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody20getLargeDataNumLimitEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x38, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody21getLargeDataSizeLimitEv(const void* self) {
    return ReadGuestField<std::size_t>(self, 0x40, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody22largeDataNumLimitIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x3c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V130GetBoardDefinitionResponseBody23largeDataSizeLimitIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry10getCommentEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x18);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry11getObjectIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::byte*>(self) + 0x48);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x69);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry12commentIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x38, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

const CommonBinary* APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry12getSmallDataEv(const void* self) {
    return reinterpret_cast<const CommonBinary*>(static_cast<const std::byte*>(self) + 0xa0);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry13getSerialRankEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x98, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry13objectIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x68, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry14getHighestRankEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x3c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry14smallDataIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xb8, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry20getHighestSerialRankEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x40, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry7getPcIdEv(const void* self) {
    return ReadGuestField<std::int32_t>(self, 0x80, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry7getRankEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x88, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V15Entry8getScoreEv(const void* self) {
    return ReadGuestField<std::int64_t>(self, 0x90, __func__);
}

const char* APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V19RecordApi26RecordScoreResponseHeaders24getXPsnAtomicOperationIdEv(const void* self) {
    const char* value = *reinterpret_cast<char* const*>(static_cast<const std::uint8_t*>(self) + 0x10);
    return value != nullptr ? value : "";
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE11getResponseERS8_() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V121GetRankingRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V122RecordScoreRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V14UserEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V15EntryEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V19RecordApi26RecordScoreResponseHeadersEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6BinaryEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE18getResponseHeadersERSB_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

static constexpr int BinaryInvalidArgument = static_cast<int>(0x80553503);
static constexpr int BinaryOutOfMemory = static_cast<int>(0x80553504);

struct CommonBinaryBufferPayload {
    void* buffer;
    std::uint64_t size;
};
static_assert(sizeof(CommonBinaryBufferPayload) == 0x10 &&
              offsetof(CommonBinaryBufferPayload, buffer) == 0 &&
              offsetof(CommonBinaryBufferPayload, size) == 8);

static void ResetBinary(CommonBinary* self) {
    const auto state = ReadGuestObject<CommonBinary>(self, __func__);
    void* destination = GuestOffsetMutable(self, offsetof(CommonBinary, buffer), sizeof(CommonBinaryBufferPayload), __func__);
    GuestRequireWritable(destination, sizeof(CommonBinaryBufferPayload), __func__);
    void* const oldBuffer = state.buffer;
    const CommonBinaryBufferPayload payload{nullptr, 0};
    GuestCopyOutChecked(destination, &payload, sizeof(payload), __func__);
    std::free(oldBuffer);
}

static int SetBinary(CommonBinary* self, const void* data, const std::uint64_t size) {
    const auto state = ReadGuestObject<CommonBinary>(self, __func__);
    GuestRequireWritable(GuestOffsetMutable(self, offsetof(CommonBinary, buffer),
                                            sizeof(CommonBinaryBufferPayload), __func__),
                         sizeof(CommonBinaryBufferPayload), __func__);
    if (size == 0) {
        ResetBinary(self);
        return 0;
    }
    if (data == nullptr) return BinaryInvalidArgument;
    if (size > SIZE_MAX) return BinaryOutOfMemory;
    const auto byteCount = static_cast<std::size_t>(size);
    GuestRequireReadable(data, byteCount, __func__);
    void* buffer = std::malloc(byteCount);
    if (buffer == nullptr) return BinaryOutOfMemory;
    auto rollback = MakeRollback([buffer] { std::free(buffer); });
    GuestCopyInChecked(buffer, data, byteCount, __func__);
    void* const oldBuffer = state.buffer;
    const CommonBinaryBufferPayload payload{buffer, size};
    CommitGuestPayload(self, offsetof(CommonBinary, buffer), payload, rollback, __func__);
    std::free(oldBuffer);
    return 0;
}

static int AppendBinary(CommonBinary* self, const void* data, const std::uint64_t size) {
    const auto state = ReadGuestObject<CommonBinary>(self, __func__);
    if (size == 0) return 0;
    if (data == nullptr) return BinaryInvalidArgument;
    GuestRequireWritable(GuestOffsetMutable(self, offsetof(CommonBinary, buffer),
                                            sizeof(CommonBinaryBufferPayload), __func__),
                         sizeof(CommonBinaryBufferPayload), __func__);
    if (size > UINT64_MAX - state.size) return BinaryOutOfMemory;
    const std::uint64_t total = state.size + size;
    if (total > SIZE_MAX) return BinaryOutOfMemory;
    const auto oldCount = static_cast<std::size_t>(state.size);
    const auto addCount = static_cast<std::size_t>(size);
    if (oldCount != 0) GuestRequireReadable(state.buffer, oldCount, __func__);
    GuestRequireReadable(data, addCount, __func__);
    auto* buffer = static_cast<std::uint8_t*>(std::malloc(static_cast<std::size_t>(total)));
    if (buffer == nullptr) return BinaryOutOfMemory;
    auto rollback = MakeRollback([buffer] { std::free(buffer); });
    if (oldCount != 0) GuestCopyInChecked(buffer, state.buffer, oldCount, __func__);
    GuestCopyInChecked(buffer + oldCount, data, addCount, __func__);
    void* const oldBuffer = state.buffer;
    const CommonBinaryBufferPayload payload{buffer, total};
    CommitGuestPayload(self, offsetof(CommonBinary, buffer), payload, rollback, __func__);
    std::free(oldBuffer);
    return 0;
}

static_assert(sizeof(CommonBinary) == 0x20 && offsetof(CommonBinary, buffer) == 0x08);
static_assert(offsetof(CommonBinary, size) == 0x10 && offsetof(CommonBinary, libContext) == 0x18);

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6BinaryC1EPNS2_10LibContextE(CommonBinary* self, void* libContext) {
    const CommonBinary value{0, nullptr, 0, libContext};
    WriteGuestObject(self, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6BinaryC2EPNS2_10LibContextE(CommonBinary* self, void* libContext) {
    _ZN3sce2Np9CppWebApi6Common6BinaryC1EPNS2_10LibContextE(self, libContext);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6BinaryD1Ev(CommonBinary* self) {
    ResetBinary(self);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6BinaryD2Ev(CommonBinary* self) {
    ResetBinary(self);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6Binary5clearEv(CommonBinary* self) {
    ResetBinary(self);
}

std::int32_t APS5_VABI _ZN3sce2Np9CppWebApi6Common6Binary21intrusive_ptr_add_refEPS3_(CommonBinary* self) {
    return GuestAtomicAddRef(self, offsetof(CommonBinary, referenceCount), __func__);
}

std::int32_t APS5_VABI _ZN3sce2Np9CppWebApi6Common6Binary21intrusive_ptr_sub_refEPS3_(CommonBinary* self) {
    return GuestAtomicSubRef(self, offsetof(CommonBinary, referenceCount), __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6Binary4sizeEv(const CommonBinary* self) {
    return static_cast<std::size_t>(ReadGuestObject<CommonBinary>(self, __func__).size);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common6Binary9getBinaryEv(const CommonBinary* self) {
    return ReadGuestObject<CommonBinary>(self, __func__).buffer;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6Binary9setBinaryEPKvm(CommonBinary* self, const void* data, const std::uint64_t size) {
    return SetBinary(self, data, size);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6Binary12appendBinaryEPKvm(CommonBinary* self, const void* data, const std::uint64_t size) {
    return AppendBinary(self, data, size);
}


void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

// Shared vector bodies. A Vector handle is an IntrusivePtr whose object is a body;
// bodies adopted from a title through the pointer/deleter constructor keep their
// 32-bit reference count at 0x30, so bodies created here do the same.
struct VectorBody {
    std::uint64_t magic;
    void* libContext;
    std::uint8_t reserved[0x20];
    std::int32_t referenceCount;
    std::int32_t elementKind;  // 1 = IntrusivePtr elements, 2 = String elements
    void* elements;
    std::uint64_t size;
    std::uint64_t capacity;
};
static_assert(sizeof(VectorBody) == 0x50 && offsetof(VectorBody, referenceCount) == 0x30);

static const VectorBody* HostVectorBody(const void* self, std::int32_t elementKind, const char* function);

static void ForgetArenaVectorBody(const void* body) {
    std::lock_guard<std::mutex> lock(g_libContextGuard);
    g_arenaVectorBodies.erase(body);
}

static bool SnapshotArenaVectorBodiesLocked(LibContextState* state, ArenaVectorContents* contents) {
    std::size_t pointerCount = 0;
    std::size_t stringCount = 0;
    for (const auto& entry : g_arenaVectorBodies) {
        if (entry.second.state != state) continue;
        const auto* body = static_cast<const VectorBody*>(entry.first);
        if (body->elements == nullptr) continue;
        if (entry.second.elementKind == 1) pointerCount += static_cast<std::size_t>(body->size);
        else if (entry.second.elementKind == 2) stringCount += static_cast<std::size_t>(body->size);
    }
    try {
        contents->pointers.reserve(pointerCount);
        contents->strings.reserve(stringCount);
        for (const auto& entry : g_arenaVectorBodies) {
            if (entry.second.state != state) continue;
            const auto* body = static_cast<const VectorBody*>(entry.first);
            if (body->elements == nullptr) continue;
            if (entry.second.elementKind == 1) {
                const auto* elements = static_cast<const IntrusivePtr*>(body->elements);
                for (std::uint64_t index = 0; index < body->size; ++index) {
                    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
                    contents->pointers.push_back(elements[index]);
                }
            } else if (entry.second.elementKind == 2) {
                const auto* elements = static_cast<const CommonString*>(body->elements);
                for (std::uint64_t index = 0; index < body->size; ++index) {
                    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
                    contents->strings.push_back(elements[index]);
                }
            }
        }
    } catch (...) {
        contents->pointers.clear();
        contents->strings.clear();
        return false;
    }
    for (auto& entry : g_arenaVectorBodies) {
        if (entry.second.state == state) entry.second.state = nullptr;
    }
    return true;
}

static void ReleaseDeferredArena(LibContextState* state) {
    for (;;) {
        const void* bodyAddress = nullptr;
        std::int32_t elementKind = 0;
        {
            std::lock_guard<std::mutex> lock(g_libContextGuard);
            for (auto it = g_arenaVectorBodies.begin(); it != g_arenaVectorBodies.end(); ++it) {
                if (it->second.state != state) continue;
                bodyAddress = it->first;
                elementKind = it->second.elementKind;
                it->second.state = nullptr;
                break;
            }
        }
        if (bodyAddress == nullptr) break;
        const auto* body = static_cast<const VectorBody*>(bodyAddress);
        if (body->elements == nullptr) continue;
        if (elementKind == 1) {
            const auto* elements = static_cast<const IntrusivePtr*>(body->elements);
            for (std::uint64_t index = 0; index < body->size; ++index) {
                IntrusivePtr element = elements[index];
                if (element.object == nullptr) continue;
                if (ArenaAddressInside(reinterpret_cast<std::uintptr_t>(element.object), state->mapping, state->mappingSize)) continue;
                ReleaseIntrusivePtr(&element, 0x00, nullptr);
            }
        } else if (elementKind == 2) {
            const auto* elements = static_cast<const CommonString*>(body->elements);
            for (std::uint64_t index = 0; index < body->size; ++index) {
                CommonString element = elements[index];
                ResetString(&element);
            }
        }
    }
    std::unique_ptr<LibContextState> owned;
    {
        std::lock_guard<std::mutex> lock(g_libContextGuard);
        owned = TakeLibContextOwnedLocked(state);
        ReleaseLibContextArena(state);
        if (g_pendingArenaUnmaps != 0) --g_pendingArenaUnmaps;
    }
    owned.reset();
}

static void APS5_VABI DestroyVectorBody(void* object) {
    auto* body = static_cast<VectorBody*>(object);
    const std::uint64_t generation = ResolveHandleGeneration(body, body->libContext);
    if (body->elementKind == 1) {
        auto* elements = static_cast<IntrusivePtr*>(body->elements);
        while (body->size > 0) {
            const std::uint64_t last = body->size - 1;
            ReleaseIntrusivePtr(&elements[last], 0x00, __func__);
            elements[last] = {};
            body->size = last;
        }
    } else if (body->elementKind == 2) {
        auto* elements = static_cast<CommonString*>(body->elements);
        while (body->size > 0) {
            const std::uint64_t last = body->size - 1;
            ResetString(&elements[last]);
            body->size = last;
        }
    }
    ForgetArenaVectorBody(body);
    LibContextDeallocate(body->libContext, body->elements);
    ForgetVectorObject(body, generation);
    LibContextDeallocate(body->libContext, body);
}

static VectorBody* VectorBodyFor(IntrusivePtr* self, const std::int32_t elementKind, const char* function,
                                 LibContextOperation& operation) {
    auto* direct = static_cast<VectorBody*>(static_cast<void*>(self));
    std::int32_t registeredKind = 0;
    if (operation.HoldArenaBody(self, &registeredKind,
                                "libSceNpCppWebApi accesses a vector body through an uninitialized or terminated LibContext")) {
        if (registeredKind != elementKind) {
            NotImplemented_nid_no_patch(function);
            return nullptr;
        }
        return direct;
    }
    if (direct != nullptr && direct->magic == VectorBodyMagic) {
        if (direct->elementKind != elementKind) {
            NotImplemented_nid_no_patch(function);
            return nullptr;
        }
        operation.Hold(direct->libContext,
                       "libSceNpCppWebApi accesses a vector body through an uninitialized or terminated LibContext");
        return direct;
    }
    auto* body = static_cast<VectorBody*>(self->object);
    if (body == nullptr) {
        operation.Hold(self->libContext, "libSceNpCppWebApi allocates through an uninitialized or terminated LibContext");
        const bool live = self->libContext != nullptr;
        body = live
            ? static_cast<VectorBody*>(LibContextAllocatePinned(self->libContext, sizeof(VectorBody), operation))
            : static_cast<VectorBody*>(std::calloc(1, sizeof(VectorBody)));
        if (body == nullptr) return nullptr;
        if (!live) ForgetArenaVectorBody(body);
        std::memset(body, 0, sizeof(VectorBody));
        body->magic = VectorBodyMagic;
        body->libContext = live ? self->libContext : nullptr;
        body->referenceCount = 1;
        body->elementKind = elementKind;
        IntrusivePtr handle = *self;
        handle.object = body;
        handle.deleter = &DestroyVectorBody;
        bool registered = false;
        auto rollback = MakeRollback([self, body, &registered] {
            if (registered) ForgetVectorHandle(self);
            LibContextDeallocate(body->libContext, body);
        });
        try {
            RememberVectorHandleValue(self, handle);
            registered = true;
        } catch (const std::bad_alloc&) {
            return nullptr;
        }
        *self = handle;
        rollback.Dismiss();
        if (operation.state != nullptr) {
            bool registered = true;
            {
                std::lock_guard<std::mutex> lock(g_libContextGuard);
                try {
                    g_arenaVectorBodies.insert_or_assign(body, ArenaVectorBodyRecord{operation.state, elementKind});
                } catch (...) {
                    registered = false;
                }
            }
            if (!registered) {
                self->object = nullptr;
                self->deleter = nullptr;
                ForgetVectorHandle(self);
                LibContextDeallocate(body->libContext, body);
                return nullptr;
            }
        }
        return body;
    }
    void* bodyContext = self->libContext;
    {
        std::lock_guard lock(VectorHandlesMutex);
        const auto found = VectorHandles.find(self);
        if (found != VectorHandles.end() && SameVectorHandle(found->second.value, *self)) {
            bodyContext = found->second.allocationContext;
        }
    }
    operation.Hold(bodyContext,
                   "libSceNpCppWebApi accesses a vector body through an uninitialized or terminated LibContext");
    if (self->deleter == &DestroyVectorBody) {
        if (!TaggedVectorObject(body) || body->elementKind != elementKind) NotImplemented_nid_no_patch(function);
    } else {
        body = const_cast<VectorBody*>(HostVectorBody(self, elementKind, function));
        if (body == nullptr) NotImplemented_nid_no_patch(function);
    }
    try {
        RememberVectorHandle(self);
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
    return body;
}

static bool VectorGrow(VectorBody* body, const std::size_t elementSize, LibContextOperation& operation) {
    if (body->size < body->capacity) return true;
    const std::uint64_t capacity = body->capacity != 0 ? body->capacity * 2 : 4;
    void* elements = ReallocateContextOrHost(body->libContext, body->elements,
                                             static_cast<std::size_t>(capacity) * elementSize, operation);
    if (elements == nullptr) return false;
    body->elements = elements;
    body->capacity = capacity;
    return true;
}


static std::uint64_t HostVectorSize(const void* self, const std::size_t elementSize, const char* function) {
    if (const auto* body = HostVectorBody(self, 0, function)) return body->size;
    if (self == nullptr) return 0;
    const auto first = ReadGuestField<std::uintptr_t>(self, 0, function);
    if (first == 0) return 0;
    const auto last = ReadGuestField<std::uintptr_t>(self, 0x10, function);
    return (last - first) / elementSize;
}

static IntrusivePtr* HostVectorElement(void* self, const std::uint64_t index, const char* function) {
    if (const auto* body = HostVectorBody(self, 1, function)) return static_cast<IntrusivePtr*>(body->elements) + index;
    if (self == nullptr) NotImplemented_nid_no_patch(function);
    auto* first = ReadGuestField<IntrusivePtr*>(self, 0, function);
    if (first == nullptr) NotImplemented_nid_no_patch(function);
    return first + index;
}

static int VectorPushBackIntrusivePtr(IntrusivePtr* self, const IntrusivePtr* element) {
    LibContextOperation operation;
    VectorBody* body = VectorBodyFor(self, 1, __func__, operation);
    if (body == nullptr) return StringOutOfMemory;
    LibContextArenaReferences references;
    references.TryHoldDistinct(&operation, element->libContext, element->object);
    const IntrusivePtr copy = *element;
    if (!VectorGrow(body, sizeof(IntrusivePtr), operation)) return StringOutOfMemory;
    auto* elements = static_cast<IntrusivePtr*>(body->elements);
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    elements[body->size] = copy;
    if (copy.object != nullptr) GuestAtomicAddRef(copy.object, ReferenceCountOffset, __func__);
    body->size += 1;
    return 0;
}

static int VectorPushBackString(IntrusivePtr* self, const CommonString* element) {
    LibContextOperation operation;
    VectorBody* body = VectorBodyFor(self, 2, __func__, operation);
    if (body == nullptr) return StringOutOfMemory;
    LibContextArenaReferences references;
    references.TryHoldDistinct(&operation, element->libContext, element->buffer);
    CommonString copy = *element;
    copy.referenceCount = 0;
    copy.buffer = nullptr;
    copy.bufferSize = 0;
    copy.libContext = body->libContext;
    if (element->buffer != nullptr) {
        const std::size_t length = std::strlen(element->buffer) + 1;
        copy.buffer = static_cast<char*>(AllocateContextOrHost(body->libContext, length, operation));
        if (copy.buffer == nullptr) return StringOutOfMemory;
        if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
        std::memcpy(copy.buffer, element->buffer, length);
        copy.bufferSize = length;
    }
    if (!VectorGrow(body, sizeof(CommonString), operation)) {
        DeallocateContextOrHost(body->libContext, copy.buffer);
        return StringOutOfMemory;
    }
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    static_cast<CommonString*>(body->elements)[body->size] = copy;
    body->size += 1;
    return 0;
}

static_assert(sizeof(CommonIterator) == 0x10 && offsetof(CommonIterator, element) == 0x08);

static void* VectorIteratorElement(const void* self, std::int32_t elementKind, std::size_t elementSize, bool end, const char* function);

static IntrusivePtr* IntrusiveVectorElements(const IntrusivePtr* self, const bool end, const char* function) {
    return static_cast<IntrusivePtr*>(VectorIteratorElement(self, 1, sizeof(IntrusivePtr), end, function));
}

static const VectorBody* HostVectorBody(const void* self, const std::int32_t elementKind, const char* function) {
    if (self == nullptr) return nullptr;
    const VectorBody* body = nullptr;
    if (TaggedVectorObject(self)) {
        body = static_cast<const VectorBody*>(self);
    } else {
        const auto value = ReadGuestObject<IntrusivePtr>(self, function);
        bool known = false;
        bool host = false;
        {
            std::lock_guard lock(VectorHandlesMutex);
            const auto found = VectorHandles.find(self);
            if (found != VectorHandles.end() && SameVectorHandle(found->second.value, value)) {
                known = true;
                host = found->second.hostBody;
            } else {
                ForgetVectorHandleLocked(self);
            }
        }
        if (known) {
            if (!host) NotImplemented_nid_no_patch(function);
            body = static_cast<const VectorBody*>(value.object);
        } else if (value.object != nullptr && value.deleter == nullptr) {
            if (!TaggedVectorObject(value.object)) NotImplemented_nid_no_patch(function);
            body = static_cast<const VectorBody*>(value.object);
        }
    }
    if (body != nullptr && elementKind != 0 && body->elementKind != elementKind) NotImplemented_nid_no_patch(function);
    return body;
}

static void* VectorIteratorElement(const void* self, const std::int32_t elementKind, const std::size_t elementSize, const bool end, const char* function) {
    if (const auto* body = HostVectorBody(self, elementKind, function)) {
        if (body->elements == nullptr) return nullptr;
        return static_cast<std::uint8_t*>(body->elements) + (end ? body->size * elementSize : 0);
    }
    if (self == nullptr) return nullptr;
    void* first = ReadGuestField<void*>(self, 0, function);
    if (!end || first == nullptr) return first;
    return ReadGuestField<void*>(self, 0x10, function);
}

static void* HostVectorBegin(void* out, const void* self, const std::int32_t elementKind, const char* function) {
    void* element = VectorIteratorElement(self, elementKind, 0, false, function);
    GuestIteratorInit(out, element, function);
    return out;
}

static void* HostVectorEnd(void* out, const void* self, const std::int32_t elementKind, const std::size_t elementSize, const char* function) {
    void* element = VectorIteratorElement(self, elementKind, elementSize, true, function);
    GuestIteratorInit(out, element, function);
    return out;
}

static void* HostIteratorAdvance(void* self, const std::size_t elementSize) {
    auto it = ReadGuestObject<CommonIterator>(self, __func__);
    it.element = static_cast<std::uint8_t*>(it.element) + elementSize;
    WriteGuestObject(self, it, __func__);
    return self;
}

static bool HostIteratorNotEqual(const void* self, const void* other) {
    const auto left = ReadGuestObject<CommonIterator>(self, __func__);
    const auto right = ReadGuestObject<CommonIterator>(other, __func__);
    return left.element != right.element;
}

static bool VectorReserve(VectorBody* body, const std::size_t elementSize, const std::uint64_t count, LibContextOperation& operation) {
    if (body->capacity >= count) return true;
    std::uint64_t capacity = body->capacity != 0 ? body->capacity : 4;
    while (capacity < count) capacity *= 2;
    void* elements = ReallocateContextOrHost(body->libContext, body->elements,
                                             static_cast<std::size_t>(capacity) * elementSize, operation);
    if (elements == nullptr) return false;
    body->elements = elements;
    body->capacity = capacity;
    return true;
}

static int HostVectorCopyFrom(IntrusivePtr* self, const IntrusivePtr* source, const char* function) {
    LibContextOperation operation;
    VectorBody* body = VectorBodyFor(self, 1, function, operation);
    if (body == nullptr) return ParameterOutOfMemory;
    LibContextArenaReferences references;
    const auto* sourceDirect = static_cast<const VectorBody*>(static_cast<const void*>(source));
    std::int32_t sourceKind = 0;
    bool sourceIsBody = references.HoldArenaBody(sourceDirect, &sourceKind,
                                                 "libSceNpCppWebApi reads a vector body through an uninitialized or terminated LibContext");
    if (!sourceIsBody) sourceIsBody = sourceDirect != nullptr && sourceDirect->magic == VectorBodyMagic;
    const auto* sourceBody = sourceIsBody ? sourceDirect : static_cast<const VectorBody*>(source->object);
    void* const sourceContext = sourceIsBody ? sourceDirect->libContext : source->libContext;
    if (sourceBody != nullptr) references.TryHoldDistinct(&operation, sourceContext, sourceBody);
    if (body != static_cast<VectorBody*>(static_cast<void*>(self)) && self->libContext == nullptr) {
        self->libContext = sourceContext;
        try {
            RememberVectorHandle(self);
        } catch (const std::bad_alloc&) {
            return ParameterOutOfMemory;
        }
    }
    if (sourceBody != nullptr && (!TaggedVectorObject(sourceBody) || sourceBody->elementKind != 1)) {
        NotImplemented_nid_no_patch(function);
        return ParameterOutOfMemory;
    }
    if (sourceBody != nullptr && body == sourceBody) return 0;
    auto* elements = static_cast<IntrusivePtr*>(body->elements);
    while (body->size > 0) {
        const std::uint64_t last = body->size - 1;
        ReleaseIntrusivePtr(&elements[last], ReferenceCountOffset, function);
        elements[last] = {};
        body->size = last;
    }
    const std::uint64_t count = sourceBody != nullptr ? sourceBody->size : 0;
    if (count == 0) return 0;
    if (!VectorReserve(body, sizeof(IntrusivePtr), count, operation)) return ParameterOutOfMemory;
    elements = static_cast<IntrusivePtr*>(body->elements);
    const auto* sourceElements = static_cast<const IntrusivePtr*>(sourceBody->elements);
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    for (std::uint64_t index = 0; index < count; ++index) {
        elements[index] = {};
        references.TryHoldDistinct(&operation, sourceElements[index].libContext, sourceElements[index].object);
        CopyIntrusivePtr(&elements[index], &sourceElements[index], ReferenceCountOffset, false);
    }
    body->size = count;
    return 0;
}

static void* CopyOnlineId(void* out, const void* self, const std::size_t memberOffset) {
    std::array<std::uint8_t, 0x14> buffer{};
    GuestCopyInChecked(buffer.data(), GuestOffsetConst(self, memberOffset, buffer.size(), __func__), buffer.size(), __func__);
    GuestCopyOutChecked(out, buffer.data(), buffer.size(), __func__);
    return out;
}

static void* CopyMemberIntrusivePtr(void* out, const void* self, const std::size_t memberOffset, const std::size_t referenceCountOffset) {
    CopyIntrusivePtr(static_cast<IntrusivePtr*>(out),
                     static_cast<const IntrusivePtr*>(GuestOffsetConst(self, memberOffset, sizeof(IntrusivePtr), __func__)),
                     referenceCountOffset);
    return out;
}

static void InitHostString(void* field, void* context) {
    CommonString empty{};
    empty.libContext = context;
    WriteGuestObject(field, empty, __func__);
}

static void DestroyHostString(void* field) {
    auto str = ReadGuestObject<CommonString>(field, __func__);
    if (str.buffer != nullptr) {
        GuestRequireWritable(field, sizeof(CommonString), __func__);
        std::free(str.buffer);
        str.buffer = nullptr;
        str.bufferSize = 0;
        WriteGuestObject(field, str, __func__);
    }
}

static int HostVectorCopyFromStrings(IntrusivePtr* self, const IntrusivePtr* source, const char* function) {
    LibContextOperation operation;
    VectorBody* body = VectorBodyFor(self, 2, function, operation);
    if (body == nullptr) return ParameterOutOfMemory;
    LibContextArenaReferences references;
    const auto* sourceDirect = static_cast<const VectorBody*>(static_cast<const void*>(source));
    std::int32_t sourceKind = 0;
    bool sourceIsBody = references.HoldArenaBody(sourceDirect, &sourceKind,
                                                 "libSceNpCppWebApi reads a vector body through an uninitialized or terminated LibContext");
    if (!sourceIsBody) sourceIsBody = sourceDirect != nullptr && sourceDirect->magic == VectorBodyMagic;
    const auto* sourceBody = sourceIsBody ? sourceDirect : static_cast<const VectorBody*>(source->object);
    void* const sourceContext = sourceIsBody ? sourceDirect->libContext : source->libContext;
    if (sourceBody != nullptr) references.TryHoldDistinct(&operation, sourceContext, sourceBody);
    if (body != static_cast<VectorBody*>(static_cast<void*>(self)) && self->libContext == nullptr) {
        self->libContext = sourceContext;
        try {
            RememberVectorHandle(self);
        } catch (const std::bad_alloc&) {
            return ParameterOutOfMemory;
        }
    }
    if (sourceBody != nullptr && (!TaggedVectorObject(sourceBody) || sourceBody->elementKind != 2)) {
        NotImplemented_nid_no_patch(function);
        return ParameterOutOfMemory;
    }
    if (sourceBody != nullptr && body == sourceBody) return 0;
    auto* elements = static_cast<CommonString*>(body->elements);
    while (body->size > 0) {
        const std::uint64_t last = body->size - 1;
        ResetString(&elements[last]);
        body->size = last;
    }
    const std::uint64_t count = sourceBody != nullptr ? sourceBody->size : 0;
    if (count == 0) return 0;
    if (!VectorReserve(body, sizeof(CommonString), count, operation)) return ParameterOutOfMemory;
    elements = static_cast<CommonString*>(body->elements);
    const auto* sourceElements = static_cast<const CommonString*>(sourceBody->elements);
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    for (std::uint64_t index = 0; index < count; ++index) {
        references.TryHoldDistinct(&operation, sourceElements[index].libContext, sourceElements[index].buffer);
        CommonString copy = sourceElements[index];
        copy.referenceCount = 0;
        copy.buffer = nullptr;
        copy.bufferSize = 0;
        copy.libContext = body->libContext;
        if (sourceElements[index].buffer != nullptr) {
            const std::size_t length = std::strlen(sourceElements[index].buffer) + 1;
            copy.buffer = static_cast<char*>(AllocateContextOrHost(body->libContext, length, operation));
            if (copy.buffer == nullptr) {
                body->size = index;
                return ParameterOutOfMemory;
            }
            std::memcpy(copy.buffer, sourceElements[index].buffer, length);
            copy.bufferSize = length;
        }
        elements[index] = copy;
    }
    body->size = count;
    return 0;
}
// --------------------------------------------------------------------------
// SessionManager2V1 and extra Common symbols, from a title dump whose modules lack
// libSceNpCppWebApi.prx.
// --------------------------------------------------------------------------

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V115LocalizedStringEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession16setMaxSpectatorsERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x14, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139RequestPlayerSessionMemberPlayerFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_32RequestCreatePlayerSessionPlayerEEEEEPNS9_INS3_32RequestPlayerSessionMemberPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToJoinPlayerSessionAsPlayerD1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V110FromMember11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38ParameterToGetPlayerSessionInvitations26setinvitationInvalidFilterEPKc(void* self, const char* filter) {
    return SetParameterText(self, filter);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V151PostPlayerSessionsSessionIdMemberPlayersRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi29ParameterToLeavePlayerSessionD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V122LocalizedStringFactory6createEPNS1_6Common10LibContextEPKcNS_4Json6ObjectEPNS5_12IntrusivePtrINS3_15LocalizedStringEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V151PostPlayerSessionsSessionIdMemberPlayersRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession20setInvitableUserTypeERKNS3_17InvitableUserTypeE(void* self, const int* value) {
    return SetSessionScalar(self, 0x78, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestRequireWritable(self, sizeof(IntrusivePtr), __func__);
    (void)GuestAtomicTarget(self, StringVectorReferenceCountOffset, __func__);
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
    GuestAtomicStoreRef(self, StringVectorReferenceCountOffset, 0, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129PostPlayerSessionsRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V115LocalizedStringEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V151PostPlayerSessionsSessionIdMemberPlayersRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi25joinPlayerSessionAsPlayerEiRKNS4_36ParameterToJoinPlayerSessionAsPlayerERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_52PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

static int AppendString(CommonString* self, const char* text, const std::size_t textLength,
                        LibContextArenaReferences& references) {
    const std::size_t oldLength = self->buffer != nullptr && self->bufferSize != 0
        ? static_cast<std::size_t>(self->bufferSize - 1) : 0;
    const std::size_t newSize = oldLength + textLength + 1;
    LibContextOperation operation;
    char* buffer = static_cast<char*>(LibContextAllocatePinned(self->libContext, newSize, operation));
    references.DropDuplicate(operation.state);
    if (buffer == nullptr) return StringOutOfMemory;
    if (const auto hook = g_stringCopyStartForTests.load(std::memory_order_acquire)) hook();
    if (oldLength != 0) std::memcpy(buffer, self->buffer, oldLength);
    std::memcpy(buffer + oldLength, text, textLength + 1);
    LibContextDeallocate(self->libContext, self->buffer);
    self->buffer = buffer;
    self->bufferSize = newSize;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6String6appendEPKc(CommonString* self, const char* text) {
    if (text == nullptr) return StringInvalidArgument;
    static_cast<void>(ReadGuestObject<CommonString>(self, __func__));
    GuestRequireWritable(GuestOffsetMutable(self, offsetof(CommonString, buffer),
                                            sizeof(CommonStringFullPayload), __func__),
                         sizeof(CommonStringFullPayload), __func__);
    std::string suffix{};
    bool outOfMemory = false;
    if (!CopyGuestCString(text, suffix, __func__, &outOfMemory)) {
        return outOfMemory ? StringOutOfMemory : StringInvalidArgument;
    }
    if (suffix.empty()) return 0;
    LibContextArenaReferences references;
    return AppendString(self, suffix.c_str(), suffix.size(), references);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6String6appendERKS3_(CommonString* self, const CommonString* source) {
    static_cast<void>(ReadGuestObject<CommonString>(self, __func__));
    const auto src = ReadGuestObject<CommonString>(source, __func__);
    GuestRequireWritable(GuestOffsetMutable(self, offsetof(CommonString, buffer),
                                            sizeof(CommonStringFullPayload), __func__),
                         sizeof(CommonStringFullPayload), __func__);
    LibContextArenaReferences references;
    references.TryHold(src.libContext, src.buffer);
    std::string suffix{};
    bool outOfMemory = false;
    if (!ReadStoredGuestString(src, suffix, __func__, &outOfMemory)) {
        return outOfMemory ? StringOutOfMemory : StringInvalidArgument;
    }
    if (suffix.empty()) return 0;
    return AppendString(self, suffix.c_str(), suffix.size(), references);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15DefaultResponseC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToJoinPlayerSessionAsPlayer9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi31ParameterToCreatePlayerSessions10initializeEPNS1_6Common10LibContextENS6_12IntrusivePtrINS3_29PostPlayerSessionsRequestBodyEEE(void* self, const std::uint64_t* context, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, true, body);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V110FromMemberEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestPlayerSessionMemberPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}


int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi29ParameterToLeavePlayerSessionC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead12getSessionIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x78);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead7getFromEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x38, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129PostPlayerSessionsRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V130PostPlayerSessionsResponseBody17getPlayerSessionsEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi18leavePlayerSessionEiRKNS4_29ParameterToLeavePlayerSessionERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi31ParameterToCreatePlayerSessionsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi27getPlayerSessionInvitationsEiRKNS4_38ParameterToGetPlayerSessionInvitationsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_54GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestPlayerSessionMemberPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V110FromMemberEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38ParameterToGetPlayerSessionInvitationsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}


void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession19setJoinableUserTypeERKNS3_16JoinableUserTypeE(void* self, const int* value) {
    return SetSessionScalar(self, 0x70, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession17setExpirationTimeERKi(void* rawSelf, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(rawSelf, 0x11c, 0x120, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession18setNonPsnSupportedERKb(void* rawSelf, const bool* value) {
    GuestSetBoolAndFlag(rawSelf, 0x121, 0x122, value, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38ParameterToGetPlayerSessionInvitationsD1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestPlayerSessionMemberPlayerEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead14sessionIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x98, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead17invitationIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi31ParameterToCreatePlayerSessionsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToJoinPlayerSessionAsPlayer10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_51PostPlayerSessionsSessionIdMemberPlayersRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, sessionId != nullptr, body);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBody16invitationsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi29ParameterToLeavePlayerSession10initializeEPNS1_6Common10LibContextEPKcSA_(void* self, const std::uint64_t* context, const char* sessionId, const char* accountId) {
    return InitializeParameter(self, context, sessionId != nullptr && accountId != nullptr);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V115LocalizedStringEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38ParameterToGetPlayerSessionInvitations9setfieldsENS1_6Common12IntrusivePtrINS6_6VectorINS6_6StringEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15DefaultResponseD1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEEC1EPS6_PNS2_10LibContextE(IntrusivePtr* self, void* body, void* libContext) {
    const IntrusivePtr handle{body, nullptr, libContext};
    WriteGuestObject(self, handle, __func__);
    RememberVectorHandle(self);
    if (body != nullptr) GuestAtomicAddRef(body, IntrusiveReferenceOffset(handle, StringVectorReferenceCountOffset), __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V133RequestPlayerSessionPlayerFactory6createEPNS1_6Common10LibContextEPKcS9_PNS5_12IntrusivePtrINS3_26RequestPlayerSessionPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi20createPlayerSessionsEiRKNS4_31ParameterToCreatePlayerSessionsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_30PostPlayerSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToJoinPlayerSessionAsPlayerC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead9fromIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x50, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V126RequestPlayerSessionPlayer15setPushContextsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_24PlayerSessionPushContextEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V127RequestPlayerSessionFactory6createEPNS1_6Common10LibContextEiNS5_12IntrusivePtrINS3_32RequestPlayerSessionMemberPlayerEEERKNS5_6VectorINS5_6StringEEENS8_INS3_15LocalizedStringEEEPNS8_INS3_20RequestPlayerSessionEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}


void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V131PlayerSessionPushContextFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_24PlayerSessionPushContextEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129PostPlayerSessionsRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEE8pushBackERKS4_(IntrusivePtr* self, const void* element) {
    return VectorPushBackString(self, static_cast<const CommonString*>(element));
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38ParameterToGetPlayerSessionInvitations10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* accountId) {
    return InitializeParameter(self, context, accountId != nullptr);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, StringVectorReferenceCountOffset, __func__, &DestroyString);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, StringVectorReferenceCountOffset, __func__, &DestroyString);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBody14getInvitationsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V136UsersPlayerSessionsInvitationForRead22receivedTimestampIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xe0, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120RequestPlayerSessionEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE11getResponseERS4_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139RequestCreatePlayerSessionPlayerFactory6createEPNS1_6Common10LibContextEPKcS9_RKNS5_6VectorINS5_12IntrusivePtrINS3_24PlayerSessionPushContextEEEEEPNSB_INS3_32RequestCreatePlayerSessionPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V136UsersPlayerSessionsInvitationForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

const char* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V113PlayerSession12getSessionIdEv(const void* self) {
    return static_cast<const char*>(self) + 0x10;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V158PostPlayerSessionsSessionIdMemberPlayersRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_26RequestPlayerSessionPlayerEEEEEPNS9_INS3_51PostPlayerSessionsSessionIdMemberPlayersRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V136PostPlayerSessionsRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_20RequestPlayerSessionEEEEEPNS9_INS3_29PostPlayerSessionsRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession28setExclusiveLeaderPrivilegesERKNS1_6Common6VectorINS5_6StringEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V57ProductEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V57ProductEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V53SkuEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V53SkuEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_17TitleCloudStorage2V110DataStatusEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_17TitleCloudStorage2V110DataStatusEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V59ContainerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V57ProductEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V57ProductEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V57ProductEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V15OwnerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V15OwnerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERSB_(const void* self, void* response) {
    if (ReadGuestField<const void*>(self, 0x08, __func__) == nullptr ||
        ReadGuestField<const void*>(self, 0x00, __func__) == nullptr) {
        return TransactionNotStarted;
    }
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv(void* self) {
    (void)self;
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE(void* self, void* context) {
    (void)self;
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv(void* self) {
    (void)self;
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE(void* self, void* context) {
    (void)self;
    (void)context;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, false, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_17TitleCloudStorage2V110DataStatusEEEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, true, __func__), __func__);
    return iterator;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V59Container11getChildrenEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x228, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainerC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer10initializeEPNS1_6Common10LibContextE(void* self, const std::uint64_t* context) {
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation != nullptr) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* implementation = AllocateParameterImplementation(ContainerImplementationSize);
    if (implementation == nullptr) return ParameterOutOfMemory;
    auto rollback = MakeRollback([implementation] { std::free(implementation); });
    ConstructCommonString(CommonStringAt(implementation, 0x00), const_cast<std::uint64_t*>(context));
    ConstructCommonString(CommonStringAt(implementation, 0x58), const_cast<std::uint64_t*>(context));
    *reinterpret_cast<void**>(static_cast<std::uint8_t*>(implementation) + 0x80) = const_cast<std::uint64_t*>(context);
    parameter.implementation = implementation;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer13isInitializedEv(const void* self) {
    return ReadGuestObject<ParameterObject>(self, __func__).implementation != nullptr;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer15setserviceLabelEi(void* self, int serviceLabel) {
    (void)self;
    (void)serviceLabel;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer15setserviceLabelEj(void* self, unsigned int serviceLabel) {
    return _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer15setserviceLabelEi(self, static_cast<int>(serviceLabel));
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer9terminateEv(void* self) {
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    void* implementation = const_cast<void*>(parameter.implementation);
    DestroyCommonString(CommonStringAt(implementation, 0x58));
    DestroyCommonString(CommonStringAt(implementation, 0x00));
    std::free(implementation);
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainerD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi12getContainerEiRKNS4_23ParameterToGetContainerERNS1_6Common11TransactionINS8_12IntrusivePtrINS8_6VectorINSA_INS3_9ContainerEEEEEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product8getLabelEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V57Product7getSkusEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x1e0, VectorReferenceCountOffset);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product7getTypeEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x1c0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product9skusIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x1f8, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi23ParameterToDownloadData11setobjectIdEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x30, 0x50);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUserC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser10setslotIdsEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x20);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser11setsortModeENS5_8SortModeE(void* self, int value) {
    SetCloudInteger(self, value, 0x7c, 0x80);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser12setaccountIdEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x0);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser7setsortENS5_4SortE(void* self, int value) {
    SetCloudInteger(self, value, 0x74, 0x78);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser8setlimitEi(void* self, int value) {
    SetCloudInteger(self, value, 0x64, 0x68);
}

void APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser9setoffsetEi(void* self, int value) {
    SetCloudInteger(self, value, 0x6c, 0x70);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser10initializeEPNS1_6Common10LibContextEPKcSA_(void* self, const std::uint64_t* context, const char* accountId, const char* slotIds) {
    const char* arguments[] = {accountId, slotIds};
    return InitializeCloudParameter(self, context, SlotStatusLayout, arguments);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser9setfieldsEPKc(void* self, const char* value) {
    return SetCloudString(self, value, 0x40, 0x60);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUser9terminateEv(void* self) {
    return TerminateCloudParameter(self, SlotStatusLayout);
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi37ParameterToGetMultiDataStatusesByUserD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V17DataApi26getMultiDataStatusesByUserEiRKNS4_37ParameterToGetMultiDataStatusesByUserERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_32GetMultiDataStatusesResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus11getDataSizeEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

const char* APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus11getObjectIdEv(const void* self) {
    return reinterpret_cast<const char*>(static_cast<const std::uint8_t*>(self) + 0x70);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus8getOwnerEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x98, ReferenceCountOffset);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V110DataStatus9getSlotIdEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0xb4, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi17TitleCloudStorage2V132GetMultiDataStatusesResponseBody17getDataStatusListEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V132GetMultiDataStatusesResponseBody23getTotalDataStatusCountEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x5c, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi17TitleCloudStorage2V15Owner12getAccountIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi10getFriendsEiRKNS4_21ParameterToGetFriendsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_18GetFriendsResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* accountId) {
    return InitializeParameter(self, context, accountId != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriendsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriendsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V111PresenceApi17getBasicPresencesEiRKNS4_28ParameterToGetBasicPresencesERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_25GetBasicPresencesResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V111PresenceApi28ParameterToGetBasicPresences10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* accountIds) {
    return InitializeParameter(self, context, accountIds != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V111PresenceApi28ParameterToGetBasicPresences9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V111PresenceApi28ParameterToGetBasicPresencesC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V111PresenceApi28ParameterToGetBasicPresencesD1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V118GetFriendsResponse10getFriendsEv(void* self) {
    return static_cast<std::uint8_t*>(self) + 0x30;
}

// --------------------------------------------------------------------------
// SessionManager2V1 PlayerSessionsApi + InGameCatalog2V5 ContainerApi and Common
// container helpers imported by titles whose dumps lack libSceNpCppWebApi.prx:
// request entry points and transactions fail SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN
// offline; parameter bookkeeping succeeds; response accessors stay unimplemented.
// --------------------------------------------------------------------------

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V149PostPlayerSessionsSessionIdInvitationsRequestBody14setInvitationsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_30RequestPlayerSessionInvitationEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28sendPlayerSessionInvitationsEiRKNS4_39ParameterToSendPlayerSessionInvitationsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_50PostPlayerSessionsSessionIdInvitationsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi17getPlayerSessionsEiRKNS4_28ParameterToGetPlayerSessionsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_29GetPlayerSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession14setCustomData2EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToAddPlayerSessionJoinableSpecifiedUsers10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_60PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, sessionId != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi37ParameterToSetPlayerSessionProperties10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_39PatchPlayerSessionsSessionIdRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, sessionId != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToChangePlayerSessionLeader9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi37ParameterToSetPlayerSessionPropertiesC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToAddPlayerSessionJoinableSpecifiedUsers9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession14setCustomData1EPKvm() {
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead16customData2IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x200, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V124GetBlockingUsersResponse9getBlocksEv(void* self) {
    return static_cast<std::uint8_t*>(self) + 0x30;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi37ParameterToSetPlayerSessionPropertiesD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi39ParameterToSendPlayerSessionInvitations10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_49PostPlayerSessionsSessionIdInvitationsRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, sessionId != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V146PatchPlayerSessionsSessionIdRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_39PatchPlayerSessionsSessionIdRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137RequestPlayerSessionInvitationFactory6createEPNS1_6Common10LibContextENS5_12IntrusivePtrINS3_2ToEEEPNS8_INS3_30RequestPlayerSessionInvitationEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody19setJoinableUserTypeERKNS3_22CustomJoinableUserTypeE(void* self, const int* value) {
    return SetSessionScalar(self, 0x3c, value, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V127ResponsePlayerSessionPlayer11getPlatformEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x18;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V125GetBasicPresencesResponse17getBasicPresencesEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28ParameterToGetPlayerSessions9setfieldsENS1_6Common12IntrusivePtrINS6_6VectorINS6_6StringEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28ParameterToGetPlayerSessions9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi29ParameterToLeavePlayerSession9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi39ParameterToSendPlayerSessionInvitationsD1Ev(void* self) {
    (void)self;
    return 0;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead14getCustomData1Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x1c8;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi16getBlockingUsersEiRKNS4_27ParameterToGetBlockingUsersERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_24GetBlockingUsersResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsers10initializeEPNS1_6Common10LibContextE(void* self, const std::uint64_t* context) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsers9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsersC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi31ParameterToCreatePlayerSessions9terminateEv(void* self) {
    return TerminateParameter(self);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead16customData1IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x1e0, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38addPlayerSessionJoinableSpecifiedUsersEiRKNS4_49ParameterToAddPlayerSessionJoinableSpecifiedUsersERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_61PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead9getLeaderEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xf8, ReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi39ParameterToSendPlayerSessionInvitationsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28ParameterToGetPlayerSessionsD1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead28getExclusiveLeaderPrivilegesEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x188, StringVectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi26setPlayerSessionPropertiesEiRKNS4_37ParameterToSetPlayerSessionPropertiesERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi25changePlayerSessionLeaderEiRKNS4_36ParameterToChangePlayerSessionLeaderERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V150PutPlayerSessionsSessionIdLeaderRequestBodyFactory6createEPNS1_6Common10LibContextERKNS_4Json5ValueEPNS5_12IntrusivePtrINS3_43PutPlayerSessionsSessionIdLeaderRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V119JoinableUserFactory6createEPNS1_6Common10LibContextERKmPNS5_12IntrusivePtrINS3_12JoinableUserEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToChangePlayerSessionLeaderD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V156PostPlayerSessionsSessionIdInvitationsRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_49PostPlayerSessionsSessionIdInvitationsRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi39ParameterToSendPlayerSessionInvitations9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28ParameterToGetPlayerSessions10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* sessionIds) {
    return InitializeParameter(self, context, sessionIds != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi28ParameterToGetPlayerSessionsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V133ResponsePlayerSessionMemberPlayer10getPlayersEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x10, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody28setExclusiveLeaderPrivilegesERKNS1_6Common6VectorINS5_6StringEEE() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V113PlayerSession9getMemberEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, ReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V19ToFactory6createEPNS1_6Common10LibContextERKmPNS5_12IntrusivePtrINS3_2ToEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToAddPlayerSessionJoinableSpecifiedUsersD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToChangePlayerSessionLeader10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_43PutPlayerSessionsSessionIdLeaderRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, sessionId != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V167PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_12JoinableUserEEEEEPNS9_INS3_60PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi36ParameterToChangePlayerSessionLeaderC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi37ParameterToSetPlayerSessionProperties9terminateEv(void* self) {
    return TerminateParameter(self);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118LeaderWithOnlineId12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody20setInvitableUserTypeERKNS3_23CustomInvitableUserTypeE(void* self, const int* value) {
    return SetSessionScalar(self, 0x44, value, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V129GetPlayerSessionsResponseBody17getPlayerSessionsEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToAddPlayerSessionJoinableSpecifiedUsersC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead14getCustomData2Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x1e8;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V127ResponsePlayerSessionPlayer12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V112JoinableUserEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsersD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V212ProfanityApi15filterProfanityEiRKNS4_26ParameterToFilterProfanityERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_23FilterProfanityResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V212ProfanityApi26ParameterToFilterProfanity10initializeEPNS1_6Common10LibContextEPKcSA_NS6_12IntrusivePtrINS3_19WebApiFilterRequestEEE(void* self, const std::uint64_t* context, const char* locale, const char* serviceLabel, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, locale != nullptr && serviceLabel != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V212ProfanityApi26ParameterToFilterProfanity9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V212ProfanityApi26ParameterToFilterProfanityC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V212ProfanityApi26ParameterToFilterProfanityD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi15ProfanityFilter2V226WebApiFilterRequestFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_19WebApiFilterRequestEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi30CommunicationRestrictionStatus2V333CommunicationRestrictionStatusApi33getCommunicationRestrictionStatusEiRKNS4_44ParameterToGetCommunicationRestrictionStatusERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_38CommunicationRestrictionStatusResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi30CommunicationRestrictionStatus2V333CommunicationRestrictionStatusApi44ParameterToGetCommunicationRestrictionStatus10initializeEPNS1_6Common10LibContextEm(void* self, const std::uint64_t* context, std::uint64_t accountId) {
    (void)accountId;
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi30CommunicationRestrictionStatus2V333CommunicationRestrictionStatusApi44ParameterToGetCommunicationRestrictionStatus9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi30CommunicationRestrictionStatus2V333CommunicationRestrictionStatusApi44ParameterToGetCommunicationRestrictionStatusC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi30CommunicationRestrictionStatus2V333CommunicationRestrictionStatusApi44ParameterToGetCommunicationRestrictionStatusD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V219WebApiFilterRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V219WebApiFilterRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V219WebApiFilterRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_18ResponseHeaderBaseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_18ResponseHeaderBaseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6StringEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6StringEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__, &DestroyString);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6StringEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__, &DestroyString);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V112JoinableUserEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118LeaderWithOnlineIdEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V112JoinableUserEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V160PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V143PutPlayerSessionsSessionIdLeaderRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorImED2Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody17setNpServiceLabelERKj(void* self, const std::uint32_t* label) {
    GuestSetScalarAndFlag<std::uint32_t>(self, 0x28, 0x2c, label, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody15setWaitsForDataERKb(void* self, const bool* value) {
    GuestSetBoolAndFlag(self, 0x79, 0x7a, value, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody17setNpServiceLabelERKj(void* self, const std::uint32_t* label) {
    GuestSetScalarAndFlag<std::uint32_t>(self, 0x44, 0x48, label, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V19BoardsApi29ParameterToGetBoardDefinition9setfieldsEPKc(void* self, const char* fields) {
    const auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterNotInitialized;
    void* implementation = const_cast<void*>(parameter.implementation);
    const int result = AssignCommonString(CommonStringAt(implementation, 0x08), fields);
    if (result < 0) return result;
    *reinterpret_cast<std::uint8_t*>(static_cast<std::uint8_t*>(implementation) + 0x28) = 1;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer14setkeepHtmlTagEb(void* self, bool value) {
    void* implementation = ReadGuestField<void*>(self, 0x08, __func__);
    if (implementation == nullptr) return;
    *reinterpret_cast<std::uint8_t*>(static_cast<std::uint8_t*>(implementation) + 0x29) = value ? 1 : 0;
    *reinterpret_cast<std::uint8_t*>(static_cast<std::uint8_t*>(implementation) + 0x2a) = 1;
}

void APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer20setuseCurrencySymbolEb(void* self, bool value) {
    void* implementation = ReadGuestField<void*>(self, 0x08, __func__);
    if (implementation == nullptr) return;
    *reinterpret_cast<std::uint8_t*>(static_cast<std::uint8_t*>(implementation) + 0x53) = value ? 1 : 0;
    *reinterpret_cast<std::uint8_t*>(static_cast<std::uint8_t*>(implementation) + 0x54) = 1;
}

IntrusivePtr APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V59Container7getSkusEv(void* self) {
    const auto result = ReadGuestField<IntrusivePtr>(self, 0x208, __func__);
    if (result.object != nullptr) GuestAtomicAddRef(result.object, VectorReferenceCountOffset, __func__);
    return result;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V122GetRankingResponseBody12entriesIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

std::int32_t APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V122GetRankingResponseBody18getTotalEntryCountEv(const void* self) {
    return ReadGuestField<std::int32_t>(self, 0x58, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi12Leaderboards2V122RecordScoreRequestBody17needsTmpRankIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x42, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku10getEndDateEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x88;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku12endDateIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xa8, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container13childrenIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x240, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container14getDescriptionEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x158;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container14getDisplayNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x88;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container14getReleaseDateEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0xa8;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container16releaseDateIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xc8, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container5getIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x38;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container7getTypeEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x1e8;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container8getLabelEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x58;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V59Container9skusIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x220, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostPlayerSessionsSessionIdInvitationsRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V112JoinableUserEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostPlayerSessionsSessionIdInvitationsRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEaSERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V12ToEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V160PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V120PlayerSessionForReadEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
 return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBase14getHeaderValueEPKcRNS2_12IntrusivePtrINS2_6StringEEE(const CommonResponseHeaderBase* self, const char* name, IntrusivePtr* value) {
    (void)name;
    (void)value;
    if (ReadGuestObject<CommonResponseHeaderBase>(self, __func__).headers == nullptr) return ParameterBodyMissing;
    NotImplemented_nid_no_patch(__func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorImE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 3, sizeof(std::uint64_t), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorImE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 3, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorImEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(std::uint64_t));
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence12getInContextEv(const void* self) {
    return ReadGuestBoolField(self, 0x21, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence15getOnlineStatusEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x1c, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi15ProfanityFilter2V223FilterProfanityResponse10getMessageEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x38;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponse13getRestrictedEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_18ResponseHeaderBaseEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_18ResponseHeaderBaseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

static_assert(sizeof(CommonResponseHeaderBase) == 0x10 && offsetof(CommonResponseHeaderBase, headers) == 0x08);

void APS5_VABI _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseC1Ev(CommonResponseHeaderBase* self) {
    const CommonResponseHeaderBase empty{};
    WriteGuestObject(self, empty, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseC2Ev(CommonResponseHeaderBase* self) {
    _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseC1Ev(self);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseD1Ev(CommonResponseHeaderBase* self) {
    (void)self;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common18ResponseHeaderBaseD2Ev(CommonResponseHeaderBase* self) {
    (void)self;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6StringEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6StringEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}


void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEE5emptyEv(const void* self) {
    return HostVectorSize(self, 24, __func__) == 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V143PutPlayerSessionsSessionIdLeaderRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V139PatchPlayerSessionsSessionIdRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V139PatchPlayerSessionsSessionIdRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEEaSERKSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V12ToEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostPlayerSessionsSessionIdInvitationsRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V112JoinableUserEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130RequestPlayerSessionInvitationEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V160PostPlayerSessionsSessionIdJoinableSpecifiedUsersRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V12ToEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorImE4sizeEv(const void* self) {
    return HostVectorSize(self, 8, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEEixEm(IntrusivePtr* self, unsigned long index) {
    return HostVectorElement(self, index, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V143PutPlayerSessionsSessionIdLeaderRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V139PatchPlayerSessionsSessionIdRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V139PatchPlayerSessionsSessionIdRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V133ResponsePlayerSessionMemberPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130RequestPlayerSessionInvitationEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V133ResponsePlayerSessionMemberPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V130RequestPlayerSessionInvitationEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorImEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118LeaderWithOnlineIdEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorImEneERKS4_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V120PlayerSessionForReadEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V130RequestPlayerSessionInvitationEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostPlayerSessionsSessionIdInvitationsRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V130RequestPlayerSessionInvitationEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V127ResponsePlayerSessionPlayerEEEE8copyFromERKS9_(void* self, const void* source) {
    return HostVectorCopyFrom(static_cast<IntrusivePtr*>(self), static_cast<const IntrusivePtr*>(source), __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku10labelIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x80, __func__);
}

struct MatchesParameter {
    void* base;
    void* implementation;
};

static constexpr int MatchesOutOfMemory = static_cast<int>(0x80553504);

static CommonString* MatchesStringAt(void* implementation, const std::size_t offset) {
    return reinterpret_cast<CommonString*>(static_cast<std::uint8_t*>(implementation) + offset);
}

static void ConstructMatchesString(CommonString* self, void* libContext) {
    self->referenceCount = 0;
    self->buffer = nullptr;
    self->bufferSize = 0;
    self->libContext = libContext;
}

static void DestroyMatchesString(CommonString* self) {
    std::free(self->buffer);
    self->buffer = nullptr;
    self->bufferSize = 0;
}

static int AssignMatchesString(CommonString* self, const char* text) {
    const auto state = ReadGuestObject<CommonString>(self, __func__);
    if (text == nullptr) return ParameterInvalidArgument;
    GuestRequireWritable(GuestOffsetMutable(self, offsetof(CommonString, buffer),
                                            sizeof(state.buffer) + sizeof(state.bufferSize), __func__),
                         sizeof(state.buffer) + sizeof(state.bufferSize), __func__);
    std::string copied;
    bool outOfMemory = false;
    if (!CopyGuestCString(text, copied, __func__, &outOfMemory)) return MatchesOutOfMemory;
    const std::size_t length = copied.size();
    char* const oldBuffer = state.buffer;
    char* const buffer = static_cast<char*>(std::malloc(length + 1));
    if (buffer == nullptr) {
        return MatchesOutOfMemory;
    }
    auto rollback = MakeRollback([buffer] { std::free(buffer); });
    std::memcpy(buffer, copied.c_str(), length + 1);
    const CommonStringBufferPayload payload{buffer, static_cast<std::uint64_t>(length + 1)};
    CommitGuestPayload(self, offsetof(CommonString, buffer), payload, rollback, __func__);
    std::free(oldBuffer);
    return 0;
}

static int InitializeMatchesParameter(void* self, const std::uint64_t* context, const bool hasText, const char* text, const std::size_t implementationSize, const std::size_t bodyOffset, const std::size_t contextOffset, const IntrusivePtr* body) {
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<MatchesParameter>(self, __func__);
    if (parameter.implementation != nullptr) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(MatchesParameter), __func__);
    void* implementation = std::calloc(1, implementationSize);
    if (implementation == nullptr) return MatchesOutOfMemory;
    auto rollback = MakeRollback([implementation, hasText] {
        if (hasText) DestroyMatchesString(MatchesStringAt(implementation, 0));
        std::free(implementation);
    });
    void* libContext = const_cast<std::uint64_t*>(context);
    if (hasText) ConstructMatchesString(MatchesStringAt(implementation, 0), libContext);
    *reinterpret_cast<void**>(static_cast<std::uint8_t*>(implementation) + contextOffset) = libContext;
    if (hasText) {
        const int result = AssignMatchesString(MatchesStringAt(implementation, 0), text);
        if (result < 0) return result;
    }
    if (body == nullptr) return ParameterBodyMissing;
    const auto bodyHandle = ReadGuestObject<IntrusivePtr>(body, __func__);
    if (bodyHandle.object == nullptr) return ParameterBodyMissing;
    GuestAtomicAddRef(bodyHandle.object, ReferenceCountOffset, __func__);
    auto* destination = reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(implementation) + bodyOffset);
    *destination = bodyHandle;
    parameter.implementation = implementation;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

static int TerminateMatchesParameter(void* self, const bool hasText, const std::size_t bodyOffset) {
    auto parameter = ReadGuestObject<MatchesParameter>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(MatchesParameter), __func__);
    void* implementation = parameter.implementation;
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    if (hasText) DestroyMatchesString(MatchesStringAt(implementation, 0));
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(implementation) + bodyOffset), ReferenceCountOffset, __func__);
    std::free(implementation);
    return 0;
}

static int InitializeGetMatchDetailParameter(void* self, const std::uint64_t* context, const char* text) {
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<MatchesParameter>(self, __func__);
    if (parameter.implementation != nullptr) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(MatchesParameter), __func__);
    void* implementation = std::calloc(1, 0x38);
    if (implementation == nullptr) return MatchesOutOfMemory;
    auto rollback = MakeRollback([implementation] {
        DestroyMatchesString(MatchesStringAt(implementation, 0));
        std::free(implementation);
    });
    void* libContext = const_cast<std::uint64_t*>(context);
    ConstructMatchesString(MatchesStringAt(implementation, 0), libContext);
    *reinterpret_cast<void**>(static_cast<std::uint8_t*>(implementation) + 0x30) = libContext;
    const int result = AssignMatchesString(MatchesStringAt(implementation, 0), text);
    if (result < 0) return result;
    parameter.implementation = implementation;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

static int TerminateGetMatchDetailParameter(void* self) {
    auto parameter = ReadGuestObject<MatchesParameter>(self, __func__);
    if (parameter.implementation == nullptr) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(MatchesParameter), __func__);
    void* implementation = parameter.implementation;
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    DestroyMatchesString(MatchesStringAt(implementation, 0));
    std::free(implementation);
    return 0;
}

static void APS5_VABI DestroyMatchesModel(void* object) {
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelString16(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelStrings16And48(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    DestroyMatchesString(MatchesStringAt(object, 48));
    std::free(object);
}

static void APS5_VABI DestroyRequestMatchPlayer(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    DestroyMatchesString(MatchesStringAt(object, 56));
    DestroyMatchesString(MatchesStringAt(object, 96));
    std::free(object);
}

static void APS5_VABI DestroyAddedPlayer(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    DestroyMatchesString(MatchesStringAt(object, 56));
    DestroyMatchesString(MatchesStringAt(object, 96));
    DestroyMatchesString(MatchesStringAt(object, 136));
    std::free(object);
}

static void ReleaseMatchesMember(void* object, const std::size_t offset, const std::size_t referenceCountOffset) {
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(object) + offset), referenceCountOffset, __func__);
}

static void APS5_VABI DestroyCreateMatchRequest(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 24));
    DestroyMatchesString(MatchesStringAt(object, 56));
    DestroyMatchesString(MatchesStringAt(object, 0x70));
    ReleaseMatchesMember(object, 152, ReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyRequestMatchTeam(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    DestroyMatchesString(MatchesStringAt(object, 48));
    ReleaseMatchesMember(object, 88, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyRequestTeamStatistic(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    ReleaseMatchesMember(object, 48, VectorReferenceCountOffset);
    ReleaseMatchesMember(object, 80, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelVectors16And48(void* object) {
    ReleaseMatchesMember(object, 16, VectorReferenceCountOffset);
    ReleaseMatchesMember(object, 48, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyUpdateMatchDetailRequest(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 24));
    DestroyMatchesString(MatchesStringAt(object, 0x48));
    ReleaseMatchesMember(object, 112, ReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyRequestMatchResults(void* object) {
    ReleaseMatchesMember(object, 32, ReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelString16AndVector48(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    ReleaseMatchesMember(object, 48, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelString16AndVector72(void* object) {
    DestroyMatchesString(MatchesStringAt(object, 16));
    ReleaseMatchesMember(object, 72, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelVector24(void* object) {
    ReleaseMatchesMember(object, 24, VectorReferenceCountOffset);
    std::free(object);
}

static void APS5_VABI DestroyMatchesModelMembers24And48(void* object) {
    ReleaseMatchesMember(object, 24, ReferenceCountOffset);
    ReleaseMatchesMember(object, 48, ReferenceCountOffset);
    std::free(object);
}

extern "C++" {
template <typename Init>
static int MatchesFactoryCreateWithInit(const void* context, IntrusivePtr* out, const std::size_t size,
                                        void (APS5_VABI* deleter)(void*), Init&& init) {
    if (context == nullptr || out == nullptr) return ParameterInvalidArgument;
    GuestRequireWritable(out, sizeof(IntrusivePtr), __func__);
    void* object = std::calloc(1, size);
    if (object == nullptr) return MatchesOutOfMemory;
    const IntrusivePtr created{object, deleter, const_cast<void*>(context)};
    *reinterpret_cast<const void**>(static_cast<std::uint8_t*>(object) + 0x08) = context;
    ReferenceCount(object, ReferenceCountOffset).store(1);
    auto rollback = MakeRollback([created] {
        if (created.deleter != nullptr) {
            created.deleter(created.object);
        } else {
            std::free(created.object);
        }
    });
    const int initResult = init(created);
    ReleaseIntrusivePtr(out, ReferenceCountOffset, __func__);
    WriteGuestObject(out, created, __func__);
    rollback.Dismiss();
    return initResult;
}
}

static int MatchesFactoryCreate(const void* context, IntrusivePtr* out, const std::size_t size, void (APS5_VABI* deleter)(void*)) {
    return MatchesFactoryCreateWithInit(context, out, size, deleter, [](const IntrusivePtr&) { return 0; });
}

static int CopyMatchesVector(IntrusivePtr* member, const IntrusivePtr* source, void* libContext) {
    if (source == nullptr) return ParameterInvalidArgument;
    const auto sourceHandle = ReadGuestObject<IntrusivePtr>(source, __func__);
    if (sourceHandle.object == nullptr) return 0;
    auto memberHandle = ReadGuestObject<IntrusivePtr>(member, __func__);
    if (memberHandle.libContext == nullptr) {
        memberHandle.libContext = libContext;
        WriteGuestObject(member, memberHandle, __func__);
    }
    const IntrusivePtr* begin = nullptr;
    const IntrusivePtr* end = nullptr;
    if (TaggedVectorObject(sourceHandle.object)) {
        const auto body = ReadGuestObject<VectorBody>(sourceHandle.object, __func__);
        if (body.elementKind != 1) return ParameterInvalidArgument;
        begin = static_cast<const IntrusivePtr*>(body.elements);
        end = body.size != 0 ? begin + body.size : begin;
    } else {
        begin = ReadGuestField<const IntrusivePtr*>(source, 0x18, __func__);
        end = ReadGuestField<const IntrusivePtr*>(source, 0x28, __func__);
    }
    for (const IntrusivePtr* element = begin; element != end; ++element) {
        const auto item = ReadGuestObject<IntrusivePtr>(element, __func__);
        if (item.object == nullptr) return ParameterInvalidArgument;
        if (VectorPushBackIntrusivePtr(member, &item) != 0) return MatchesOutOfMemory;
    }
    return 0;
}

static int SetMatchesStringAndFlag(void* self, const std::size_t stringOffset, const std::size_t flagOffset,
                                   const char* value, const char* function) {
    auto* stringMember = reinterpret_cast<CommonString*>(GuestOffsetMutable(self, stringOffset, sizeof(CommonString), function));
    const auto state = ReadGuestObject<CommonString>(stringMember, function);
    if (value == nullptr) return ParameterInvalidArgument;
    GuestRequireWritable(GuestOffsetMutable(stringMember, offsetof(CommonString, buffer),
                                            sizeof(state.buffer) + sizeof(state.bufferSize), function),
                         sizeof(state.buffer) + sizeof(state.bufferSize), function);
    GuestRequireWritable(GuestOffsetMutable(self, flagOffset, sizeof(std::uint8_t), function),
                         sizeof(std::uint8_t), function);
    std::string copied;
    bool outOfMemory = false;
    if (!CopyGuestCString(value, copied, function, &outOfMemory)) return MatchesOutOfMemory;
    const std::size_t length = copied.size();
    char* const oldBuffer = state.buffer;
    char* const buffer = static_cast<char*>(std::malloc(length + 1));
    if (buffer == nullptr) return MatchesOutOfMemory;
    auto rollback = MakeRollback([buffer] { std::free(buffer); });
    std::memcpy(buffer, copied.c_str(), length + 1);
    GuestRequireWritable(GuestOffsetMutable(self, flagOffset, sizeof(std::uint8_t), function),
                         sizeof(std::uint8_t), function);
    const CommonStringBufferPayload payload{buffer, static_cast<std::uint64_t>(length + 1)};
    CommitGuestPayload(stringMember, offsetof(CommonString, buffer), payload, rollback, function);
    WriteGuestField<std::uint8_t>(self, flagOffset, 1, function);
    std::free(oldBuffer);
    return 0;
}

static int SetMatchesIntrusivePtrAndFlag(void* self, const std::size_t memberOffset, const std::size_t flagOffset,
                                         const IntrusivePtr* value, const std::size_t referenceCountOffset,
                                         const bool requireNonNullObject, const char* function) {
    if (value == nullptr) return ParameterBodyMissing;
    if (requireNonNullObject && ReadGuestObject<IntrusivePtr>(value, function).object == nullptr) return ParameterBodyMissing;
    auto* member = reinterpret_cast<IntrusivePtr*>(GuestOffsetMutable(self, memberOffset, sizeof(IntrusivePtr), function));
    GuestRequireWritable(member, sizeof(IntrusivePtr), function);
    GuestRequireWritable(GuestOffsetMutable(self, flagOffset, sizeof(std::uint8_t), function),
                         sizeof(std::uint8_t), function);
    AssignIntrusivePtr(member, value, referenceCountOffset, function);
    WriteGuestField<std::uint8_t>(self, flagOffset, 1, function);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V111AddedPlayer12setAccountIdEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 96, 128, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V111AddedPlayer13setPlayerNameEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 56, 88, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V111AddedPlayer9setTeamIdEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 136, 168, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V113RemovedPlayer9setReasonERKNS3_11LeaveReasonE(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 48, 52, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V116JoinMatchRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V116RequestMatchTeam10setMembersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_13RequestMemberEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 88, 112, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V116RequestMatchTeam11setTeamNameEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 48, 80, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V117LeaveMatchRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118AddedPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_11AddedPlayerEEE(void* self, const char* name, std::int32_t playerType, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0xb0, &DestroyAddedPlayer, [name, playerType](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 56), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 96), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 136), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x30) = playerType;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118CreateMatchRequest13setCustomDataEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 0x70, 0x90, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118CreateMatchRequest15setInGameRosterERKNS1_6Common12IntrusivePtrINS3_19RequestInGameRosterEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 152, 176, value, ReferenceCountOffset, true, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118CreateMatchRequest17setExpirationTimeERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 92, 96, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118CreateMatchRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118CreateMatchRequest9setZoneIdEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 56, 88, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118RequestMatchPlayer12setAccountIdEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 96, 128, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118RequestMatchPlayer13setPlayerNameEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 56, 88, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118RequestTeamResults20setTeamMemberResultsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_23RequestTeamMemberResultEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 72, 96, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V118RequestTeamResults8setScoreERKd(void* self, const double* value) {
    GuestSetScalarAndFlag<double>(self, 56, 64, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V119RequestInGameRoster10setPlayersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_18RequestMatchPlayerEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 16, 40, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V119RequestInGameRoster8setTeamsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_16RequestMatchTeamEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 48, 72, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V119RequestMatchResults20setCompetitiveResultERKNS1_6Common12IntrusivePtrINS3_24RequestCompetitiveResultEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 32, 56, value, ReferenceCountOffset, true, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V119RequestMatchResults20setCooperativeResultERKNS3_24RequestCooperativeResultE(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 20, 24, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120RemovedPlayerFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_13RemovedPlayerEEE(void* self, const char* name, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x38, &DestroyMatchesModelString16, [name](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        return AssignMatchesString(MatchesStringAt(handle.object, 16), name);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120ReportResultsRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120ReportResultsRequest18setMatchStatisticsERKNS1_6Common12IntrusivePtrINS3_22RequestMatchStatisticsEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 48, 72, value, ReferenceCountOffset, true, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120RequestMemberFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_13RequestMemberEEE(void* self, const char* name, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x30, &DestroyMatchesModelString16, [name](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        return AssignMatchesString(MatchesStringAt(handle.object, 16), name);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120RequestPlayerResults8setScoreERKd(void* self, const double* value) {
    GuestSetScalarAndFlag<double>(self, 56, 64, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120RequestTeamStatistic23setTeamMemberStatisticsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_26RequestTeamMemberStatisticEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 80, 104, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V120RequestTeamStatistic8setStatsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_19AdditionalStatisticEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 48, 72, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V122RequestMatchStatistics17setTeamStatisticsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_20RequestTeamStatisticEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 48, 72, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V122RequestMatchStatistics19setPlayerStatisticsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_22RequestPlayerStatisticEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 16, 40, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V123JoinMatchRequestFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_11AddedPlayerEEEEEPNS9_INS3_16JoinMatchRequestEEE(void* self, const IntrusivePtr* players, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x30, &DestroyMatchesModelVector24, [players](const IntrusivePtr& handle) {
        return CopyMatchesVector(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(handle.object) + 24), players, handle.libContext);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V123RequestMatchTeamFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_16RequestMatchTeamEEE(void* self, const char* name, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x78, &DestroyRequestMatchTeam, [name](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 48), handle.libContext);
        return AssignMatchesString(MatchesStringAt(handle.object, 16), name);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124LeaveMatchRequestFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_13RemovedPlayerEEEEEPNS9_INS3_17LeaveMatchRequestEEE(void* self, const IntrusivePtr* players, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x30, &DestroyMatchesModelVector24, [players](const IntrusivePtr& handle) {
        return CopyMatchesVector(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(handle.object) + 24), players, handle.libContext);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124RequestCompetitiveResult14setTeamResultsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_18RequestTeamResultsEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 48, 72, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124RequestCompetitiveResult16setPlayerResultsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_20RequestPlayerResultsEEEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 16, 40, value, VectorReferenceCountOffset, false, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchDetailRequest13setCustomDataEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 0x48, 0x68, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchDetailRequest15setInGameRosterERKNS1_6Common12IntrusivePtrINS3_19RequestInGameRosterEEE(void* self, const IntrusivePtr* value) {
    return SetMatchesIntrusivePtrAndFlag(self, 112, 136, value, ReferenceCountOffset, true, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchDetailRequest17setExpirationTimeERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 60, 64, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchDetailRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchDetailRequest9setZoneIdEPKc(void* self, const char* value) {
    return SetMatchesStringAndFlag(self, 24, 56, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V124UpdateMatchStatusRequest17setNpServiceLabelERKi(void* self, const int* value) {
    GuestSetScalarAndFlag<std::int32_t>(self, 16, 20, value, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V125CreateMatchRequestFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_18CreateMatchRequestEEE(void* self, const char* name, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0xb8, &DestroyCreateMatchRequest, [name](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 24), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 56), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 0x70), handle.libContext);
        return AssignMatchesString(MatchesStringAt(handle.object, 24), name);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V125RequestMatchPlayerFactory6createEPNS1_6Common10LibContextEPKcNS3_10PlayerTypeEPNS5_12IntrusivePtrINS3_18RequestMatchPlayerEEE(void* self, const char* name, std::int32_t playerType, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x88, &DestroyRequestMatchPlayer, [name, playerType](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 56), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 96), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x30) = playerType;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V125RequestTeamResultsFactory6createEPNS1_6Common10LibContextEPKciPNS5_12IntrusivePtrINS3_18RequestTeamResultsEEE(void* self, const char* name, std::int32_t rank, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x68, &DestroyMatchesModelString16AndVector72, [name, rank](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x30) = rank;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V126AdditionalStatisticFactory6createEPNS1_6Common10LibContextEPKcS9_PNS5_12IntrusivePtrINS3_19AdditionalStatisticEEE(void* self, const char* name, const char* value, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x50, &DestroyMatchesModelStrings16And48, [name, value](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 48), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        return AssignMatchesString(MatchesStringAt(handle.object, 48), value);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V126RequestInGameRosterFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_19RequestInGameRosterEEE(void* self, IntrusivePtr* out) {
    return MatchesFactoryCreate(self, out, 0x50, &DestroyMatchesModelVectors16And48);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V126RequestMatchResultsFactory6createEPNS1_6Common10LibContextENS3_14ResultsVersionEPNS5_12IntrusivePtrINS3_19RequestMatchResultsEEE(void* self, std::int32_t version, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x40, &DestroyRequestMatchResults, [version](const IntrusivePtr& handle) {
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x10) = version;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V127ReportResultsRequestFactory6createEPNS1_6Common10LibContextENS5_12IntrusivePtrINS3_19RequestMatchResultsEEEPNS8_INS3_20ReportResultsRequestEEE(void* self, const IntrusivePtr* results, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x50, &DestroyMatchesModelMembers24And48, [results](const IntrusivePtr& handle) {
        if (results == nullptr || ReadGuestObject<IntrusivePtr>(results, __func__).object == nullptr) return ParameterBodyMissing;
        CopyIntrusivePtr(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(handle.object) + 24), results, ReferenceCountOffset);
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V127RequestPlayerResultsFactory6createEPNS1_6Common10LibContextEPKciPNS5_12IntrusivePtrINS3_20RequestPlayerResultsEEE(void* self, const char* name, std::int32_t rank, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x48, &DestroyMatchesModelString16, [name, rank](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x30) = rank;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V127RequestTeamStatisticFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_20RequestTeamStatisticEEE(void* self, const char* name, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x70, &DestroyRequestTeamStatistic, [name](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        return AssignMatchesString(MatchesStringAt(handle.object, 16), name);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V129RequestMatchStatisticsFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_22RequestMatchStatisticsEEE(void* self, IntrusivePtr* out) {
    return MatchesFactoryCreate(self, out, 0x50, &DestroyMatchesModelVectors16And48);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V129RequestPlayerStatisticFactory6createEPNS1_6Common10LibContextEPKcRKNS5_6VectorINS5_12IntrusivePtrINS3_19AdditionalStatisticEEEEEPNSB_INS3_22RequestPlayerStatisticEEE(void* self, const char* name, const IntrusivePtr* statistics, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x48, &DestroyMatchesModelString16AndVector48, [name, statistics](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        return CopyMatchesVector(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(handle.object) + 48), statistics, handle.libContext);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V130RequestTeamMemberResultFactory6createEPNS1_6Common10LibContextEPKcdPNS5_12IntrusivePtrINS3_23RequestTeamMemberResultEEE(void* self, const char* name, double score, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x38, &DestroyMatchesModelString16, [name, score](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        *reinterpret_cast<double*>(static_cast<std::uint8_t*>(handle.object) + 0x30) = score;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V131RequestCompetitiveResultFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_24RequestCompetitiveResultEEE(void* self, IntrusivePtr* out) {
    return MatchesFactoryCreate(self, out, 0x50, &DestroyMatchesModelVectors16And48);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V131UpdateMatchDetailRequestFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_24UpdateMatchDetailRequestEEE(void* self, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0xa8, &DestroyUpdateMatchDetailRequest, [](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 24), handle.libContext);
        ConstructMatchesString(MatchesStringAt(handle.object, 0x48), handle.libContext);
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V131UpdateMatchStatusRequestFactory6createEPNS1_6Common10LibContextENS3_12UpdateStatusEPNS5_12IntrusivePtrINS3_24UpdateMatchStatusRequestEEE(void* self, std::int32_t status, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x20, &DestroyMatchesModel, [status](const IntrusivePtr& handle) {
        *reinterpret_cast<std::int32_t*>(static_cast<std::uint8_t*>(handle.object) + 0x18) = status;
        return 0;
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V133RequestTeamMemberStatisticFactory6createEPNS1_6Common10LibContextEPKcRKNS5_6VectorINS5_12IntrusivePtrINS3_19AdditionalStatisticEEEEEPNSB_INS3_26RequestTeamMemberStatisticEEE(void* self, const char* name, const IntrusivePtr* statistics, IntrusivePtr* out) {
    return MatchesFactoryCreateWithInit(self, out, 0x48, &DestroyMatchesModelString16AndVector48, [name, statistics](const IntrusivePtr& handle) {
        ConstructMatchesString(MatchesStringAt(handle.object, 16), handle.libContext);
        const int assigned = AssignMatchesString(MatchesStringAt(handle.object, 16), name);
        if (assigned < 0) return assigned;
        return CopyMatchesVector(reinterpret_cast<IntrusivePtr*>(static_cast<std::uint8_t*>(handle.object) + 48), statistics, handle.libContext);
    });
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi10leaveMatchEiRKNS4_21ParameterToLeaveMatchERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi11createMatchEiRKNS4_22ParameterToCreateMatchERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_19CreateMatchResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi13reportResultsEiRKNS4_24ParameterToReportResultsERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi14getMatchDetailEiRKNS4_25ParameterToGetMatchDetailERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_22GetMatchDetailResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi17updateMatchDetailEiRKNS4_28ParameterToUpdateMatchDetailERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi17updateMatchStatusEiRKNS4_28ParameterToUpdateMatchStatusERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi20ParameterToJoinMatch10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_16JoinMatchRequestEEE(void* self, const std::uint64_t* context, const char* text, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, true, text, 0x40, 0x20, 0x38, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi20ParameterToJoinMatch9terminateEv(void* self) {
    return TerminateMatchesParameter(self, true, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi20ParameterToJoinMatchC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi20ParameterToJoinMatchD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi21ParameterToLeaveMatch10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_17LeaveMatchRequestEEE(void* self, const std::uint64_t* context, const char* text, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, true, text, 0x40, 0x20, 0x38, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi21ParameterToLeaveMatch9terminateEv(void* self) {
    return TerminateMatchesParameter(self, true, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi21ParameterToLeaveMatchC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi21ParameterToLeaveMatchD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi22ParameterToCreateMatch10initializeEPNS1_6Common10LibContextENS6_12IntrusivePtrINS3_18CreateMatchRequestEEE(void* self, const std::uint64_t* context, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, false, nullptr, 0x20, 0x00, 0x18, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi22ParameterToCreateMatch9terminateEv(void* self) {
    return TerminateMatchesParameter(self, false, 0x00);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi22ParameterToCreateMatchC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi22ParameterToCreateMatchD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi24ParameterToReportResults10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_20ReportResultsRequestEEE(void* self, const std::uint64_t* context, const char* text, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, true, text, 0x40, 0x20, 0x38, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi24ParameterToReportResults9terminateEv(void* self) {
    return TerminateMatchesParameter(self, true, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi24ParameterToReportResultsC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi24ParameterToReportResultsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetail10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* text) {
    return InitializeGetMatchDetailParameter(self, context, text);
}

void APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetail17setnpServiceLabelEi(void* self, int label) {
    auto* parameter = static_cast<MatchesParameter*>(self);
    if (parameter->implementation == nullptr) return;
    auto* implementation = static_cast<std::uint8_t*>(parameter->implementation);
    *reinterpret_cast<std::int32_t*>(implementation + 0x20) = label;
    *(implementation + 0x24) = 1;
}

void APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetail7setviewENS5_4ViewE(void* self, int view) {
    auto* parameter = static_cast<MatchesParameter*>(self);
    if (parameter->implementation == nullptr) return;
    auto* implementation = static_cast<std::uint8_t*>(parameter->implementation);
    *reinterpret_cast<std::int32_t*>(implementation + 0x28) = view;
    *(implementation + 0x2c) = 1;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetail9terminateEv(void* self) {
    return TerminateGetMatchDetailParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetailC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi25ParameterToGetMatchDetailD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchDetail10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_24UpdateMatchDetailRequestEEE(void* self, const std::uint64_t* context, const char* text, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, true, text, 0x40, 0x20, 0x38, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchDetailC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchDetailD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchStatus10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_24UpdateMatchStatusRequestEEE(void* self, const std::uint64_t* context, const char* text, const IntrusivePtr* body) {
    return InitializeMatchesParameter(self, context, true, text, 0x40, 0x20, 0x38, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchStatus9terminateEv(void* self) {
    return TerminateMatchesParameter(self, true, 0x20);
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchStatusC1Ev(void* self) {
    const MatchesParameter empty{};
    WriteGuestObject(self, empty, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi28ParameterToUpdateMatchStatusD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi7Matches2V18MatchApi9joinMatchEiRKNS4_20ParameterToJoinMatchERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V119CreateMatchResponse10getMatchIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V119RequestInGameRoster10teamsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V119RequestInGameRoster12playersIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x28, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V122GetMatchDetailResponse10getMatchIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V122GetMatchDetailResponse13getActivityIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x60;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V122GetMatchDetailResponse13getCustomDataEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x138;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi7Matches2V122GetMatchDetailResponse15customDataIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x158, __func__);
}


bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku10priceIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xd8, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku8getPriceEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0xd4, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku15getDisplayPriceEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0xe0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer7setsortENS5_4SortE() {
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku18originalPriceIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x108, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product14getDescriptionEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x130;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product14getReleaseDateEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x80;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku23getDisplayOriginalPriceEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x110;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product14getDisplayNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x60;
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku16getOriginalPriceEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x104, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku25displayOriginalPriceIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x130, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku8getLabelEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x60;
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer9setoffsetEi() {
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product16releaseDateIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xa0, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer15setcontainerIdsEPKc(void* self, const char* containerIds) {
    return SetParameterText(self, containerIds);
}

int APS5_VABI _ZN3sce2Np9CppWebApi13InGameCatalog2V512ContainerApi23ParameterToGetContainer8setlimitEi() {
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V53Sku17displayPriceIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x100, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi13InGameCatalog2V57Product5getIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEEaSERKSE_(void* self, const void* source) {
    auto* dst = static_cast<std::uint64_t*>(self);
    const auto* src = static_cast<const std::uint64_t*>(source);
    dst[0] = src[0];
    dst[1] = src[1];
    return self;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEE5emptyEv(const void* self) {
    return HostVectorSize(self, 24, __func__) == 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V57ProductEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_13InGameCatalog2V53SkuEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEC1ERKSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x30);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEEC1ERKSE_(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V53SkuEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_13InGameCatalog2V53SkuEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V59ContainerEEEE5emptyEv(const void* self) {
    return HostVectorSize(self, 24, __func__) == 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEaSERKSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x30, __func__);
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEppEv(CommonIterator* self) {
    auto iterator = ReadGuestObject<CommonIterator>(self, __func__);
    iterator.element = static_cast<CommonString*>(iterator.element) + 1;
    WriteGuestObject(self, iterator, __func__);
    return self;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_6StringEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEE8copyFromERKS5_(void* self, const void* source) {
    return HostVectorCopyFromStrings(static_cast<IntrusivePtr*>(self), static_cast<const IntrusivePtr*>(source), __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEneERKS5_(const CommonIterator* self, const CommonIterator* other) {
    return ReadGuestObject<CommonIterator>(self, __func__).element != ReadGuestObject<CommonIterator>(other, __func__).element;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    return static_cast<CommonIterator*>(HostVectorEnd(iterator, self, 2, sizeof(CommonString), __func__));
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6StringeqEPKc(const CommonString* self, const char* other) {
    const auto current = ReadGuestObject<CommonString>(self, __func__);
    if (other == nullptr) return 0;
    return CompareGuestStringsEqual(current.buffer, current.bufferSize, other, 0, __func__) ? 1 : 0;
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    return static_cast<CommonIterator*>(HostVectorBegin(iterator, self, 2, __func__));
}


void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_6StringEEdeEv(const CommonIterator* self) {
    return static_cast<CommonString*>(ReadGuestObject<CommonIterator>(self, __func__).element);
}

// --------------------------------------------------------------------------
// UserProfile2V1 model accessors, CommunicationRestrictionStatus plumbing and
// the remaining Common instantiations, from the same dump whose modules lack
// libSceNpCppWebApi.prx.
// --------------------------------------------------------------------------

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile19personalDetailIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x40, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi28ParameterToGetPublicProfiles9terminateEv() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfileC1EPNS1_6Common10LibContextE(void* self, void* context) {
    ZeroGuestBytes(self, 0xc1, __func__);
    WriteGuestField<void*>(self, 0x08, context, __func__);
    InitHostString(GuestOffsetMutable(self, 0x48, sizeof(CommonString), __func__), context);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi28ParameterToGetPublicProfiles10initializeEPNS1_6Common10LibContextEPKc() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile25isOfficiallyVerifiedIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xaa, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence14accountIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x18, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresence12setAccountIdERKm(void* self, const std::uint64_t* accountId) {
    GuestSetScalarAndFlag<std::uint64_t>(self, 0x10, 0x18, accountId, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresenceC1EPNS1_6Common10LibContextE(void* self, void* context) {
    ZeroGuestBytes(self, 0x23, __func__);
    WriteGuestField<void*>(self, 0x08, context, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V114PersonalDetailEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresence12setInContextERKb(void* self, const bool* inContext) {
    GuestSetBoolAndFlag(self, 0x21, 0x22, inContext, __func__);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends9setoffsetEi() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile11setOnlineIdERK13SceNpOnlineId(void* self, const void* onlineId) {
    std::array<std::uint8_t, 0x14> id{};
    GuestCopyInChecked(id.data(), onlineId, id.size(), __func__);
    GuestRequireWritable(self, 0x25, __func__);
    GuestCopyOutChecked(GuestOffsetMutable(self, 0x10, id.size(), __func__), id.data(), id.size(), __func__);
    WriteGuestField<std::uint8_t>(self, 0x24, 1, __func__);
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile17getPersonalDetailEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x28, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1ERKSB_(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile11getOnlineIdEv(void* out, const void* self) {
    std::array<std::uint8_t, 0x14> id{};
    GuestCopyInChecked(id.data(), GuestOffsetConst(self, 0x10, id.size(), __func__), id.size(), __func__);
    GuestCopyOutChecked(out, id.data(), id.size(), __func__);
    return out;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEEaSERKSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail14getDisplayNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x88;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile13onlineIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x24, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence14inContextIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x22, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V114PersonalDetailEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEC1ERKS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V112BasicProfileEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfileD1Ev(void* self) {
    auto* object = static_cast<std::uint8_t*>(self);
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(object + 0x90), StringVectorReferenceCountOffset, __func__);
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(object + 0x70), VectorReferenceCountOffset, __func__);
    DestroyHostString(object + 0x48);
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(object + 0x28), ReferenceCountOffset, __func__);
    return self;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile23getIsOfficiallyVerifiedEv(const void* self) {
    return ReadGuestBoolField(self, 0xa9, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi17getPublicProfilesEiRKNS4_28ParameterToGetPublicProfilesERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_25GetPublicProfilesResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V113BasicPresenceEEEEEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEEaSERKSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x30, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V125GetPublicProfilesResponse11getProfilesEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends8setlimitEi() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile23setIsOfficiallyVerifiedERKb(void* self, const bool* verified) {
    GuestSetBoolAndFlag(self, 0xa9, 0xaa, verified, __func__);
    return 0;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V113BasicPresence17onlineStatusIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x20, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi28ParameterToGetPublicProfilesD1Ev() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi28ParameterToGetPublicProfilesC1Ev() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEaSERKS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, 0x00, __func__);
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresenceD1Ev(void* self) {
    return self;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsers8setlimitEi() {
    return 0;
}

std::int64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5getIdEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V19BlocksApi27ParameterToGetBlockingUsers9setoffsetEi() {
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V113BasicPresence15setOnlineStatusERKNS3_12OnlineStatusE(void* self, const std::uint32_t* status) {
    GuestSetScalarAndFlag<std::uint32_t>(self, 0x1c, 0x20, status, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEENS4_INS2_18ResponseHeaderBaseEEEEaSERKSB_(void* self, const void* source) {
    std::array<std::uint64_t, 2> state{};
    GuestCopyInChecked(state.data(), source, sizeof(state), __func__);
    GuestCopyOutChecked(self, state.data(), sizeof(state), __func__);
    return self;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}




int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi15getGameSessionsEiRKNS4_26ParameterToGetGameSessionsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_27GetGameSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi16leaveGameSessionEiRKNS4_27ParameterToLeaveGameSessionERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi18createGameSessionsEiRKNS4_29ParameterToCreateGameSessionsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_28PostGameSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi23joinGameSessionAsPlayerEiRKNS4_34ParameterToJoinGameSessionAsPlayerERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_50PostGameSessionsSessionIdMemberPlayersResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi24setGameSessionPropertiesEiRKNS4_35ParameterToSetGameSessionPropertiesERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessions10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* a1) {
    return InitializeParameter(self, context, a1 != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessions9setfieldsENS1_6Common12IntrusivePtrINS6_6VectorINS6_6StringEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessions9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessionsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessionsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi27ParameterToLeaveGameSession10initializeEPNS1_6Common10LibContextEPKcSA_(void* self, const std::uint64_t* context, ...) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi27ParameterToLeaveGameSession9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi27ParameterToLeaveGameSessionC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi27ParameterToLeaveGameSessionD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi29ParameterToCreateGameSessions10initializeEPNS1_6Common10LibContextENS6_12IntrusivePtrINS3_27PostGameSessionsRequestBodyEEE(void* self, const std::uint64_t* context, ...) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi29ParameterToCreateGameSessions9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi29ParameterToCreateGameSessionsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi29ParameterToCreateGameSessionsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi34ParameterToJoinGameSessionAsPlayer10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_49PostGameSessionsSessionIdMemberPlayersRequestBodyEEE(void* self, const std::uint64_t* context, ...) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi34ParameterToJoinGameSessionAsPlayer9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi34ParameterToJoinGameSessionAsPlayerC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi34ParameterToJoinGameSessionAsPlayerD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi35ParameterToSetGameSessionProperties10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_37PatchGameSessionsSessionIdRequestBodyEEE(void* self, const std::uint64_t* context, ...) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi35ParameterToSetGameSessionProperties9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi35ParameterToSetGameSessionPropertiesC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi35ParameterToSetGameSessionPropertiesD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V118RequestGameSession14setCustomData1EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V118RequestGameSession14setCustomData2EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V118RequestGameSession16setMaxSpectatorsERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x14, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V118RequestGameSession19setUsePlayerSessionERKb(void* self, const bool* value) {
    return SetSessionScalar(self, 0x91, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession16setSwapSupportedERKb(void* self, const bool* value) {
    return SetSessionScalar(self, 0x119, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession19setLeaderPrivilegesERKNS1_6Common6VectorINS5_6StringEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V124RequestGameSessionPlayer12setJoinStateERKNS3_16InitialJoinStateE(void* self, const int* value) {
    return SetSessionScalar(self, 0x74, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V124RequestGameSessionPlayer15setPushContextsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_22GameSessionPushContextEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V125RequestGameSessionFactory6createEPNS1_6Common10LibContextEiNS5_12IntrusivePtrINS3_30RequestGameSessionMemberPlayerEEERKNS5_6VectorINS5_6StringEEEPNS8_INS3_18RequestGameSessionEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V127GetGameSessionsResponseBody15getGameSessionsEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V128PostGameSessionsResponseBody15getGameSessionsEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V128RequestJoinGameSessionPlayer12setJoinStateERKNS3_16InitialJoinStateE(void* self, const int* value) {
    return SetSessionScalar(self, 0x74, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V128RequestJoinGameSessionPlayer15setPushContextsERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_22GameSessionPushContextEEEEE() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V129GameSessionPushContextFactory6createEPNS1_6Common10LibContextEPKcPNS5_12IntrusivePtrINS3_22GameSessionPushContextEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V131RequestGameSessionPlayerFactory6createEPNS1_6Common10LibContextEPKcS9_PNS5_12IntrusivePtrINS3_24RequestGameSessionPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V134PostGameSessionsRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_18RequestGameSessionEEEEEPNS9_INS3_27PostGameSessionsRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V135RequestJoinGameSessionPlayerFactory6createEPNS1_6Common10LibContextEPKcS9_PNS5_12IntrusivePtrINS3_28RequestJoinGameSessionPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137PatchGameSessionsSessionIdRequestBody14setCustomData1EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137PatchGameSessionsSessionIdRequestBody14setCustomData2EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137PatchGameSessionsSessionIdRequestBody16setMaxSpectatorsERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x18, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137RequestGameSessionMemberPlayerFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_24RequestGameSessionPlayerEEEEEPNS9_INS3_30RequestGameSessionMemberPlayerEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody14setCustomData1EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody14setCustomData2EPKvm() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody16setMaxSpectatorsERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x18, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V144PatchGameSessionsSessionIdRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_37PatchGameSessionsSessionIdRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V156PostGameSessionsSessionIdMemberPlayersRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_28RequestJoinGameSessionPlayerEEEEEPNS9_INS3_49PostGameSessionsSessionIdMemberPlayersRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSD_ESD_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv(const void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliSB_PvEPFvliSF_ESF_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS4_PvEPFvliS9_ES9_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V123SubmitTicketRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V123SubmitTicketRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V123SubmitTicketRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19AttributeEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19AttributeEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V114RepresentativeEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118MatchmakingForReadEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127PostGameSessionsRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127PostGameSessionsRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127PostGameSessionsRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130RequestGameSessionMemberPlayerEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130RequestGameSessionMemberPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V130RequestGameSessionMemberPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V137PatchGameSessionsSessionIdRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V137PatchGameSessionsSessionIdRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V137PatchGameSessionsSessionIdRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostGameSessionsSessionIdMemberPlayersRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostGameSessionsSessionIdMemberPlayersRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V149PostGameSessionsSessionIdMemberPlayersRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V122SetDataInfoRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V122SetDataInfoRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V122SetDataInfoRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi25UploadDataResponseHeadersEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi25UploadDataResponseHeadersEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V113RemovedPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V113RemovedPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V113RequestMemberEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V113RequestMemberEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V117LeaveMatchRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V117LeaveMatchRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V117LeaveMatchRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118CreateMatchRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118CreateMatchRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118CreateMatchRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestInGameRosterEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestInGameRosterEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestMatchResultsEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestMatchResultsEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestMatchResultsEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120ReportResultsRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120ReportResultsRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120ReportResultsRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122RequestMatchStatisticsEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122RequestMatchStatisticsEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V123RequestTeamMemberResultEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V123RequestTeamMemberResultEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124RequestCompetitiveResultEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124RequestCompetitiveResultEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEE5resetEPS6_(IntrusivePtr* self, void* object) {
    ResetIntrusivePtrObject(self, object, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchStatusRequestEE5resetEPS6_(IntrusivePtr* self, void* object) {
    ResetIntrusivePtrObject(self, object, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchStatusRequestEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchStatusRequestEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchStatusRequestEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V126RequestTeamMemberStatisticEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V126RequestTeamMemberStatisticEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_13InGameCatalog2V59ContainerEEEEEEC1ERSA_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x30);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V111GameSessionEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V118GameSessionForReadEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}


int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE5startEPNS2_10LibContextEm() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE8sendDataEPKvm() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEED1Ev(void* self) {
    (void)self;
    return 0;
}


int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V111GameSessionEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V111AddedPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V111AddedPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V111AddedPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RemovedPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RemovedPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RemovedPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RequestMemberEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RequestMemberEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RequestMemberEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V119AdditionalStatisticEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V122RequestPlayerStatisticEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V123RequestTeamMemberResultEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V123RequestTeamMemberResultEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V123RequestTeamMemberResultEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V126RequestTeamMemberStatisticEEEE8pushBackERKS8_(IntrusivePtr* self, const IntrusivePtr* element) {
    return VectorPushBackIntrusivePtr(self, element);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V126RequestTeamMemberStatisticEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V126RequestTeamMemberStatisticEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_6StringEE7reserveEi(IntrusivePtr* self, const std::int32_t count) {
    if (count < 0) return 0;
    LibContextOperation operation;
    auto* body = VectorBodyFor(self, 2, __func__, operation);
    if (body == nullptr) return VectorOutOfMemory;
    if (body->size > static_cast<std::uint64_t>(count)) return 0;
    if (!VectorReserve(body, sizeof(CommonString), static_cast<std::uint64_t>(count), operation)) return VectorOutOfMemory;
    return 0;
}



















































































const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail11getLastNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x60;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail12getFirstNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail13getMiddleNameEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x38;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail13lastNameIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x80, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail14firstNameIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail15middleNameIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x58, __func__);
}













const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V111GameSession12getSessionIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V114Representative11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V114Representative12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead14getCustomData1Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0xd0;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead14getCustomData2Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0xf0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead14getMatchmakingEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x110, ReferenceCountOffset);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead16customData1IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xe8, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead16customData2IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x108, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead16matchmakingIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x128, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead17getRepresentativeEv(void* out, void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xb0, ReferenceCountOffset);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead19representativeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xc8, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118LeaderWithOnlineId11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118MatchmakingForRead10getOfferIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead11leaderIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x110, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121PlayerForTicketCreateEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V123SubmitTicketRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V19RecordApi26RecordScoreResponseHeadersEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V111GameSessionEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V114RepresentativeEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118MatchmakingForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118RequestGameSessionEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V122GameSessionPushContextEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124PlayerSessionPushContextEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124RequestGameSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128RequestJoinGameSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V137PatchGameSessionsSessionIdRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi25UploadDataResponseHeadersEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V111AddedPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V113RemovedPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116JoinMatchRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V117LeaveMatchRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118CreateMatchRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V118RequestTeamResultsEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestInGameRosterEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V119RequestMatchResultsEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120ReportResultsRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestPlayerResultsEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122GetMatchDetailResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V122RequestMatchStatisticsEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124RequestCompetitiveResultEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchDetailRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_7Matches2V124UpdateMatchStatusRequestEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}


struct RankingUserVector {
    IntrusivePtr inlineElement;
    IntrusivePtr* begin;
    IntrusivePtr* capacityEnd;
    IntrusivePtr* end;
    std::int32_t references;
    const void* context;
};

struct RankingParameterState {
    int boardId;
    IntrusivePtr body;
    std::uint8_t hasBody;
    const void* context;
};

static_assert(sizeof(RankingUserVector) == 0x40 && offsetof(RankingUserVector, references) == 0x30);
static_assert(sizeof(RankingParameterState) == 0x30 && offsetof(RankingParameterState, hasBody) == 0x20);

static int CreateRankingModel(const std::uint64_t* context, IntrusivePtr* out, std::size_t size,
                              void (APS5_VABI* destroy)(void*)) {
    if (!context || !out) return ParameterInvalidArgument;
    if (!ReadGuestObject<std::uint64_t>(context, __func__)) return ParameterOutOfMemory;
    return MatchesFactoryCreate(context, out, size, destroy);
}

static void ConstructRankingVector(RankingUserVector* vector, const void* context) {
    GuestRequireWritable(vector, sizeof(RankingUserVector), __func__);
    RankingUserVector value{};
    value.begin = value.capacityEnd = value.end = reinterpret_cast<IntrusivePtr*>(
        GuestOffsetMutable(vector, offsetof(RankingUserVector, inlineElement), sizeof(IntrusivePtr), __func__));
    value.context = context;
    WriteGuestObject(vector, value, __func__);
}

static void DestroyRankingVector(RankingUserVector* vector) {
    auto state = ReadGuestObject<RankingUserVector>(vector, __func__);
    auto* inlineSlot = reinterpret_cast<IntrusivePtr*>(
        GuestOffsetMutable(vector, offsetof(RankingUserVector, inlineElement), sizeof(IntrusivePtr), __func__));
    while (state.end != state.begin) {
        auto* last = state.end - 1;
        ReleaseIntrusivePtr(last, ReferenceCountOffset, __func__);
        WriteGuestObject(last, IntrusivePtr{}, __func__);
        state.end = last;
        WriteGuestField(vector, offsetof(RankingUserVector, end), state.end, __func__);
    }
    if (state.begin != inlineSlot) {
        void* heap = state.begin;
        state.begin = inlineSlot;
        state.end = inlineSlot;
        state.capacityEnd = inlineSlot;
        WriteGuestObject(vector, state, __func__);
        std::free(heap);
    }
}

static bool ReserveRankingUsers(RankingUserVector* vector, std::size_t capacity) {
    if (capacity > static_cast<std::size_t>(PTRDIFF_MAX) / sizeof(IntrusivePtr)) return false;
    auto state = ReadGuestObject<RankingUserVector>(vector, __func__);
    GuestRequireWritable(vector, sizeof(RankingUserVector), __func__);
    auto* inlineSlot = reinterpret_cast<IntrusivePtr*>(
        GuestOffsetMutable(vector, offsetof(RankingUserVector, inlineElement), sizeof(IntrusivePtr), __func__));
    const auto size = state.end - state.begin;
    void* heap = state.begin == inlineSlot ? nullptr : state.begin;
    auto* data = static_cast<IntrusivePtr*>(std::realloc(heap, capacity * sizeof(IntrusivePtr)));
    if (!data) return false;
    state.begin = data;
    state.end = data + size;
    state.capacityEnd = data + capacity;
    WriteGuestObject(vector, state, __func__);
    return true;
}

static void ReleaseRankingUsers(IntrusivePtr* member) {
    const auto handle = ReadGuestObject<IntrusivePtr>(member, __func__);
    auto* vector = static_cast<RankingUserVector*>(handle.object);
    if (!vector || GuestAtomicSubRef(vector, offsetof(RankingUserVector, references), __func__) != 1) return;
    auto rollback = MakeRollback([vector] {
        try {
            GuestAtomicAddRef(vector, offsetof(RankingUserVector, references), __func__);
        } catch (...) {
        }
    });
    if (handle.deleter) {
        handle.deleter(vector);
    } else {
        DestroyRankingVector(vector);
        std::free(vector);
    }
    rollback.Dismiss();
}

static void APS5_VABI DestroyRankingRequest(void* object) {
    auto* data = static_cast<std::uint8_t*>(object);
    ReleaseRankingUsers(reinterpret_cast<IntrusivePtr*>(data + 0x60));
    ReleaseIntrusivePtr(reinterpret_cast<IntrusivePtr*>(data + 0x40), VectorReferenceCountOffset, __func__);
    std::free(object);
}

static int SetRankingInteger(void* self, std::size_t offset, const int* input) {
    const int value = ReadGuestObject<int>(input, __func__);
    GuestSetScalarAndFlag(self, offset, offset + sizeof(value), input, __func__);
    return value;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V111UserFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_4UserEEE(const std::uint64_t* context, IntrusivePtr* out) {
    return CreateRankingModel(context, out, 0x28, &DestroyMatchesModel);
}

std::uint64_t APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V14User12setAccountIdERKm(void* self, const std::uint64_t* input) {
    const auto value = ReadGuestObject<std::uint64_t>(input, __func__);
    GuestSetScalarAndFlag<std::uint64_t>(self, 0x10, 0x18, input, __func__);
    return value;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V14User7setPcIdERKi(void* self, const int* value) {
    return SetRankingInteger(self, 0x1c, value);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V128GetRankingRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_21GetRankingRequestBodyEEE(const std::uint64_t* context, IntrusivePtr* out) {
    return CreateRankingModel(context, out, 0x80, &DestroyRankingRequest);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody8setGroupERKNS3_5GroupE(void* self, const int* value) {
    return SetRankingInteger(self, 0x18, value);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody8setLimitERKi(void* self, const int* value) {
    return SetRankingInteger(self, 0x20, value);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody9setOffsetERKi(void* self, const int* value) {
    return SetRankingInteger(self, 0x30, value);
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody18setStartSerialRankERKi(void* self, const int* value) {
    return SetRankingInteger(self, 0x38, value);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V14UserEEEEC1EPNS2_10LibContextE(void* self, const void* context) {
    ConstructRankingVector(static_cast<RankingUserVector*>(self), context);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V14UserEEEE8pushBackERKS8_(void* self, const IntrusivePtr* input) {
    auto* vector = static_cast<RankingUserVector*>(self);
    auto state = ReadGuestObject<RankingUserVector>(vector, __func__);
    GuestRequireWritable(vector, sizeof(RankingUserVector), __func__);
    const auto value = ReadGuestObject<IntrusivePtr>(input, __func__);
    if (state.end == state.capacityEnd) {
        const auto size = static_cast<std::size_t>(state.end - state.begin);
        if (!ReserveRankingUsers(vector, size ? 2 * size : 8)) return ParameterOutOfMemory;
        state = ReadGuestObject<RankingUserVector>(vector, __func__);
    }
    CopyIntrusivePtr(state.end, &value, ReferenceCountOffset);
    state.end += 1;
    WriteGuestObject(vector, state, __func__);
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V14UserEEEED1Ev(void* self) {
    DestroyRankingVector(static_cast<RankingUserVector*>(self));
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V121GetRankingRequestBody8setUsersERKNS1_6Common6VectorINS5_12IntrusivePtrINS3_4UserEEEEE(void* self, const void* users) {
    void* context = ReadGuestField<void*>(self, 0x08, __func__);
    const auto source = ReadGuestObject<RankingUserVector>(users, __func__);
    auto* member = reinterpret_cast<IntrusivePtr*>(GuestOffsetMutable(self, 0x60, sizeof(IntrusivePtr), __func__));
    const auto previous = ReadGuestObject<IntrusivePtr>(member, __func__);
    GuestRequireWritable(self, 0x79, __func__);
    const auto count = static_cast<std::size_t>(source.end - source.begin);
    if (count > static_cast<std::size_t>(PTRDIFF_MAX) / sizeof(IntrusivePtr)) return ParameterOutOfMemory;
    if (count != 0) GuestRequireReadable(source.begin, count * sizeof(IntrusivePtr), __func__);
    auto* copy = static_cast<RankingUserVector*>(std::malloc(sizeof(RankingUserVector)));
    if (!copy) return ParameterOutOfMemory;
    ConstructRankingVector(copy, context);
    auto rollback = MakeRollback([copy] {
        DestroyRankingVector(copy);
        std::free(copy);
    });
    if (!ReserveRankingUsers(copy, count < 4 ? 8 : 2 * count)) return ParameterOutOfMemory;
    for (std::size_t i = 0; i < count; ++i) {
        const auto item = ReadGuestObject<IntrusivePtr>(source.begin + i, __func__);
        CopyIntrusivePtr(copy->end, &item, ReferenceCountOffset);
        ++copy->end;
    }
    copy->references = 1;
    IntrusivePtr prevCopy = previous;
    ReleaseRankingUsers(&prevCopy);
    const IntrusivePtr updated{copy, nullptr, context};
    WriteGuestObject(member, updated, __func__);
    WriteGuestField<std::uint8_t>(self, 0x78, 1, __func__);
    rollback.Dismiss();
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi21ParameterToGetRanking10initializeEPNS1_6Common10LibContextEi(void* self, const std::uint64_t* context, int boardId) {
    if (!context) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    if (parameter.implementation) return ParameterAlreadyInitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    auto* state = static_cast<RankingParameterState*>(AllocateParameterImplementation(sizeof(RankingParameterState)));
    if (!state) return ParameterOutOfMemory;
    auto rollback = MakeRollback([state] { std::free(state); });
    state->boardId = boardId;
    state->context = context;
    parameter.implementation = state;
    WriteGuestObject(self, parameter, __func__);
    rollback.Dismiss();
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi21ParameterToGetRanking24setgetRankingRequestBodyENS1_6Common12IntrusivePtrINS3_21GetRankingRequestBodyEEE(void* self, const IntrusivePtr* body) {
    auto* state = static_cast<RankingParameterState*>(const_cast<void*>(ReadGuestObject<ParameterObject>(self, __func__).implementation));
    if (!state) return;
    AssignIntrusivePtr(&state->body, body, ReferenceCountOffset, __func__);
    state->hasBody = 1;
}

int APS5_VABI _ZN3sce2Np9CppWebApi12Leaderboards2V17ViewApi21ParameterToGetRanking9terminateEv(void* self) {
    auto parameter = ReadGuestObject<ParameterObject>(self, __func__);
    auto* state = static_cast<RankingParameterState*>(const_cast<void*>(parameter.implementation));
    if (!state) return ParameterTerminatedUninitialized;
    GuestRequireWritable(self, sizeof(ParameterObject), __func__);
    ReleaseIntrusivePtr(&state->body, ReferenceCountOffset, __func__);
    std::free(state);
    parameter.implementation = nullptr;
    WriteGuestObject(self, parameter, __func__);
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V111GameSessionEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V118GameSessionForReadEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V118GameSessionForReadEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V120PlayerSessionForReadEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE18getResponseHeadersERSB_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE18getResponseHeadersERS7_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}


std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_13InGameCatalog2V57ProductEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V113RequestMemberEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V116RequestMatchTeamEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V118RequestMatchPlayerEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_7Matches2V120RequestTeamStatisticEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}















const char* APS5_VABI _ZNK3sce2Np9CppWebApi6Common6String5c_strEv(const CommonString* self) {
    const auto current = ReadGuestObject<CommonString>(self, __func__);
    return current.buffer != nullptr ? current.buffer : "";
}



void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, StringVectorReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEEC1EPS6_PFvS8_EPNS2_10LibContextE(IntrusivePtr* self, void* body, void (APS5_VABI* deleter)(void*), void* libContext) {
    const IntrusivePtr handle{body, deleter, libContext};
    WriteGuestObject(self, handle, __func__);
    RememberVectorHandle(self);
    if (body != nullptr) GuestAtomicAddRef(body, IntrusiveReferenceOffset(handle, StringVectorReferenceCountOffset), __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V126RequestPlayerSessionPlayerEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}


std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ScalarVectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorImEEEaSERS6_(IntrusivePtr* self, const IntrusivePtr* source) {
    AssignIntrusivePtr(self, source, ScalarVectorReferenceCountOffset, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common6String5emptyEv(const CommonString* self) {
    const auto current = ReadGuestObject<CommonString>(self, __func__);
    if (current.buffer == nullptr) return 1;
    return ReadGuestObject<char>(current.buffer, __func__) == '\0' ? 1 : 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi16getPublicProfileEiRKNS4_27ParameterToGetPublicProfileERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_24GetPublicProfileResponseEEENSA_INS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi27ParameterToGetPublicProfile10initializeEPNS1_6Common10LibContextEPKc() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi27ParameterToGetPublicProfile9terminateEv() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi27ParameterToGetPublicProfileC1Ev() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V115BasicProfileApi27ParameterToGetPublicProfileD1Ev() {
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

// ---------------------------------------------------------------------------
// SessionManager::V1::PlayerSessionsApi::getFriendsPlayerSessions family.
// Layouts measured in the titles' bundled libSceNpCppWebApi (build J03341606): Friend has
// accountId at +0x10, accountIdIsSet at +0x18, IntrusivePtr<Vector<FriendJoined
// PlayerSession>> at +0x30 and playerSessionsIsSet at +0x48; FriendJoined
// PlayerSession has String sessionId at +0x10 and sessionIdIsSet at +0x30.
// The vector is the real inline Vector<IntrusivePtr<T>> layout: begin at +0x18,
// end at +0x28, refcount at +0x30 and 0x18-byte elements.
// ---------------------------------------------------------------------------

static_assert(sizeof(CommonConstIterator) == 0x10 && offsetof(CommonConstIterator, element) == 0x8);
static constexpr std::size_t FriendVectorBegin = 0x18;
static constexpr std::size_t FriendVectorEnd = 0x28;
static constexpr std::size_t FriendVectorElementSize = 0x18;
static constexpr std::size_t FriendVectorReferenceCount = 0x30;
static constexpr std::size_t FriendPlayerSessions = 0x30;

static const void* FriendVectorReadPointer(const void* self, const std::size_t offset) {
    return ReadGuestField<const void*>(self, offset, __func__);
}

static std::uint64_t FriendVectorSize(const void* self) {
    const auto begin = reinterpret_cast<std::uintptr_t>(FriendVectorReadPointer(self, FriendVectorBegin));
    const auto end = reinterpret_cast<std::uintptr_t>(FriendVectorReadPointer(self, FriendVectorEnd));
    return static_cast<std::uint64_t>((end - begin) / FriendVectorElementSize);
}

static void* FriendVectorElement(void* self, const std::uint64_t index) {
    return static_cast<std::uint8_t*>(const_cast<void*>(FriendVectorReadPointer(self, FriendVectorBegin))) +
           index * FriendVectorElementSize;
}

static CommonConstIterator FriendVectorIterator(const void* self, const std::size_t offset) {
    return CommonConstIterator(0, const_cast<void*>(FriendVectorReadPointer(self, offset)));
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi35ParameterToGetFriendsPlayerSessionsC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi35ParameterToGetFriendsPlayerSessionsD1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi35ParameterToGetFriendsPlayerSessions10initializeEPNS1_6Common10LibContextE(void* self, const std::uint64_t* context) {
    return InitializeParameter(self, context, true);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi35ParameterToGetFriendsPlayerSessions9terminateEv(void* self) {
    return TerminateParameter(self);
}

static bool TransactionStarted(const void* self) {
    if (self == nullptr) return false;
    std::array<std::uint64_t, 2> words{};
    GuestCopyInChecked(words.data(), self, sizeof(words), __func__);
    return words[0] != 0 && words[1] != 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi24getFriendsPlayerSessionsEiRKNS4_35ParameterToGetFriendsPlayerSessionsERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_36GetFriendsPlayerSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE(int self, const void* parameter, void* transaction) {
    (void)self;
    (void)parameter;
    if (!TransactionStarted(transaction)) return TransactionNotStarted;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

IntrusivePtr APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V136GetFriendsPlayerSessionsResponseBody10getFriendsEv(const void* self) {
    IntrusivePtr result;
    CopyIntrusivePtr(&result, reinterpret_cast<const IntrusivePtr*>(
        static_cast<const std::uint8_t*>(self) + FriendPlayerSessions), FriendVectorReferenceCount);
    return result;
}

IntrusivePtr APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V16Friend17getPlayerSessionsEv(const void* self) {
    IntrusivePtr result;
    CopyIntrusivePtr(&result, reinterpret_cast<const IntrusivePtr*>(
        static_cast<const std::uint8_t*>(self) + FriendPlayerSessions), FriendVectorReferenceCount);
    return result;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V114PersonalDetailEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V16AvatarEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V16AvatarEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V112BasicProfileEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V16AvatarEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

std::size_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE(void* self, const std::uint64_t* context) {
    (void)self;
    if (context == nullptr) return ParameterInvalidArgument;
    if (ReadGuestObject<std::uint64_t>(context, __func__) == 0) return ParameterNotInitialized;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, IntrusivePtr* response) {
    (void)response;
    if (!TransactionStarted(self)) return TransactionNotStarted;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V136GetFriendsPlayerSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V16FriendEEC1ERKS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V16FriendEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V16FriendEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V16FriendEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V16FriendEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V125FriendJoinedPlayerSessionEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V125FriendJoinedPlayerSessionEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V125FriendJoinedPlayerSessionEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V125FriendJoinedPlayerSessionEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V16FriendEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, FriendVectorReferenceCount, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V16FriendEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V16FriendEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V125FriendJoinedPlayerSessionEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, FriendVectorReferenceCount, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V125FriendJoinedPlayerSessionEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V125FriendJoinedPlayerSessionEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

const char* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V16Friend12getAccountIdEv(const void* self) {
    return ReadGuestField<const char*>(self, 0x10, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V16Friend14accountIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x18, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V16Friend19playerSessionsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V125FriendJoinedPlayerSession12getSessionIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x10);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V125FriendJoinedPlayerSession14sessionIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEE4sizeEv(const void* self) {
    return FriendVectorSize(self);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEE5emptyEv(const void* self) {
    return FriendVectorReadPointer(self, FriendVectorBegin) == FriendVectorReadPointer(self, FriendVectorEnd);
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEE5beginEv(const void* self) {
    return FriendVectorIterator(self, FriendVectorBegin);
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEE3endEv(const void* self) {
    return FriendVectorIterator(self, FriendVectorEnd);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEEixEm(const void* self, const std::uint64_t index) {
    return FriendVectorElement(const_cast<void*>(self), index);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V125FriendJoinedPlayerSessionEEEEixEm(void* self, const std::uint64_t index) {
    return FriendVectorElement(self, index);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEED1Ev(void* self) {
    (void)self;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEEppEv(void* self) {
    auto* iterator = static_cast<CommonConstIterator*>(self);
    iterator->element = static_cast<std::uint8_t*>(iterator->element) + FriendVectorElementSize;
    return iterator;
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEEdeEv(const void* self) {
    return ReadGuestObject<CommonConstIterator>(self, __func__).element;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V16FriendEEEEneERKS9_(const void* self, const void* other) {
    return GuestConstIteratorNotEqual(self, other, __func__);
}
int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS9_PvEPFvliSD_ESD_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSD_ESD_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE21setOnFinishedCallbackEPFvliS8_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE21setOnFinishedCallbackEPFvliS6_PvEPFvliSD_ESD_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE21setOnFinishedCallbackEPFvliS4_PvEPFvliSC_ESC_(void* self, void* handler, void* handlerWithArgument, void* argument) {
    return SetTransactionCallback(self, handler, handlerWithArgument, argument);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V118GetFriendsResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetBlockingUsersResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetBasicPresencesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V125GetPublicProfilesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V130PostPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V154GetUsersAccountIdPlayerSessionsInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V152PostPlayerSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE28setResponseInformationOptionEP37SceNpWebApi2ResponseInformationOption(void* self, void* option) {
    return SetResponseInformationOption(self, option);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS2_18ResponseHeaderBaseEEEE28getResponseInformationOptionEv(const void* self) {
    return GetResponseInformationOption(self);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSB_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V161PostPlayerSessionsSessionIdJoinableSpecifiedUsersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_7Matches2V119CreateMatchResponseEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE18getResponseHeadersERSB_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6VectorINS4_INS1_13InGameCatalog2V59ContainerEEEEEEENS4_INS2_18ResponseHeaderBaseEEEE18getResponseHeadersERSD_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common15TransactionBaseINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE18getResponseHeadersERSA_(const void* self, void* headers) {
    return GetResponseHeaders(self, headers);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEED1Ev(void* self) {
    (void)self;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEEC1Ev(void* self) {
    ZeroGuestBytes(self, 0x10, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEED1Ev(void* self) {
    (void)self;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE5startEPNS2_10LibContextE(void* self, void* context) {
    (void)self;
    (void)context;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE5startEPNS2_10LibContextE(void* self, void* context) {
    (void)self;
    (void)context;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE6finishEv(void* self) {
    (void)self;
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common19UpStreamTransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE6finishEv(void* self) {
    (void)self;
    return TransactionNotStarted;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V122UploadDataResponseBodyEEENS4_INS6_7DataApi25UploadDataResponseHeadersEEEE11hasResponseEv(const void* self) {

    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V18LocationEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V18LocationEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19SubmitterEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V113PlayerForReadEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V118PlayerForOfferReadEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V19AttributeEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEEppEv(void* self) {
    auto* iterator = static_cast<CommonConstIterator*>(self);
    iterator->element = static_cast<std::uint8_t*>(iterator->element) + sizeof(IntrusivePtr);
    return iterator;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, true, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, false, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, true, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, false, __func__), __func__);
    return iterator;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv(const void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEEC1ERKSB_(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_17TitleCloudStorage2V132GetMultiDataStatusesResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv(const void* self) {

    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv(const void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS2_6BinaryEEENS4_INS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEEE11hasResponseEv(const void* self) {

    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_(const void* self, void* response) {
    (void)self;
    (void)response;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_11Matchmaking2V124SubmitTicketResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv(const void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_15DefaultResponseENS2_12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEEE11hasResponseEv(const void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi25UploadDataResponseHeadersEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi26SetDataInfoResponseHeadersEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_17TitleCloudStorage2V17DataApi27DownloadDataResponseHeadersEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi26ParameterToGetGameSessions18setjoinStateFilterEPKc(void* self, const char* text) {
    return SetParameterText(self, text);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi29getJoinedPlayerSessionsByUserEiRKNS4_40ParameterToGetJoinedPlayerSessionsByUserERNS1_6Common11TransactionINS8_12IntrusivePtrINS3_43GetUsersAccountIdPlayerSessionsResponseBodyEEENSA_INS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi38setPlayerSessionMemberSystemPropertiesEiRKNS4_49ParameterToSetPlayerSessionMemberSystemPropertiesERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi40ParameterToGetJoinedPlayerSessionsByUser10initializeEPNS1_6Common10LibContextEPKc(void* self, const std::uint64_t* context, const char* accountId) {
    return InitializeParameter(self, context, accountId != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi40ParameterToGetJoinedPlayerSessionsByUser9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi40ParameterToGetJoinedPlayerSessionsByUserC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi40ParameterToGetJoinedPlayerSessionsByUserD1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi41deletePlayerSessionJoinableSpecifiedUsersEiRKNS4_52ParameterToDeletePlayerSessionJoinableSpecifiedUsersERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToSetPlayerSessionMemberSystemProperties10initializeEPNS1_6Common10LibContextEPKcSA_NS6_12IntrusivePtrINS3_55PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEEE(void* self, const std::uint64_t* context, const char* first, const char* second, const IntrusivePtr* body) {
    return InitializeParameterWithBody(self, context, first != nullptr && second != nullptr, body);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToSetPlayerSessionMemberSystemProperties9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToSetPlayerSessionMemberSystemPropertiesC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi49ParameterToSetPlayerSessionMemberSystemPropertiesD1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi52ParameterToDeletePlayerSessionJoinableSpecifiedUsers10initializeEPNS1_6Common10LibContextEPKcSA_(void* self, const std::uint64_t* context, const char* first, const char* second) {
    return InitializeParameter(self, context, first != nullptr && second != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi52ParameterToDeletePlayerSessionJoinableSpecifiedUsers9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi52ParameterToDeletePlayerSessionJoinableSpecifiedUsersC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V117PlayerSessionsApi52ParameterToDeletePlayerSessionJoinableSpecifiedUsersD1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead21getSupportedPlatformsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x90, 0x38);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead21getSupportedPlatformsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x90, 0x38);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession15setJoinDisabledERKb(void* self, const bool* value) {
    return SetSessionScalar(self, 0x38, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V120RequestPlayerSession22setDisableSystemUiMenuERKNS1_6Common6VectorINS5_6StringEEE(void* self, const IntrusivePtr* value) {
    (void)self;
    (void)value;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V124RequestGameSessionPlayer14setCustomData1EPKvm(void* self, const void* data, std::size_t size) {
    (void)self;
    (void)data;
    (void)size;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V126PlayerSessionMemberForRead10getPlayersEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x10, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V126PlayerSessionMemberForRead13getSpectatorsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V128RequestJoinGameSessionPlayer14setCustomData1EPKvm(void* self, const void* data, std::size_t size) {
    (void)self;
    (void)data;
    (void)size;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V132RequestCreatePlayerSessionPlayer14setCustomData1EPKvm(void* self, const void* data, std::size_t size) {
    (void)self;
    (void)data;
    (void)size;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V137PatchGameSessionsSessionIdRequestBody13setMaxPlayersERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x10, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody13setMaxPlayersERKi(void* self, const int* value) {
    return SetSessionScalar(self, 0x10, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody15setJoinDisabledERKb(void* self, const bool* value) {
    return SetSessionScalar(self, 0x1d, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody16setSwapSupportedERKb(void* self, const bool* value) {
    return SetSessionScalar(self, 0xe9, value, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V139PatchPlayerSessionsSessionIdRequestBody22setDisableSystemUiMenuERKNS1_6Common6VectorINS5_6StringEEE(void* self, const IntrusivePtr* value) {
    (void)self;
    (void)value;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBody17getPlayerSessionsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V150PutPlayerSessionsSessionIdLeaderRequestBodyFactory6createEPNS1_6Common10LibContextERKmPKcPNS5_12IntrusivePtrINS3_43PutPlayerSessionsSessionIdLeaderRequestBodyEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V155PatchPlayerSessionsSessionIdMembersAccountIdRequestBody14setCustomData1EPKvm(void* self, const void* data, std::size_t size) {
    (void)self;
    (void)data;
    (void)size;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V162PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyFactory6createEPNS1_6Common10LibContextEPNS5_12IntrusivePtrINS3_55PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEEE(void* self) {
    (void)self;
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEEC1Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V126PlayerSessionMemberForReadEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V119PlayerSessionPlayerEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V122PlayerSessionSpectatorEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, VectorReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5startEPNS2_10LibContextE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_14SessionManager2V155PostPlayerSessionsSessionIdMemberSpectatorsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, true, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, false, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEE3endEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, true, __func__), __func__);
    return iterator;
}

CommonIterator* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEE5beginEv(CommonIterator* iterator, const IntrusivePtr* self) {
    GuestIteratorInit(iterator, IntrusiveVectorElements(self, false, __func__), __func__);
    return iterator;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer14getCustomData1Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x80;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer16customData1IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x98, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer16getJoinTimestampEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x50;
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead13getMaxPlayersEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x5c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead15maxPlayersIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x60, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead19getCreatedTimestampEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x38;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead21createdTimestampIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x58, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead23supportedPlatformsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xa8, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118LeaderWithOnlineId11getPlatformEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer11getPlatformEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer14getCustomData1Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x70;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer16customData1IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x88, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V119PlayerSessionPlayer16getJoinTimestampEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x50;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead11memberIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x88, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead13getMaxPlayersEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x5c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead14sessionIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead15getJoinDisabledEv(const void* self) {
    return ReadGuestBoolField(self, 0x89, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead15maxPlayersIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x60, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead16getMaxSpectatorsEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x64, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead18maxSpectatorsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x68, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead19getCreatedTimestampEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x38;
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead20getInvitableUserTypeEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x15c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead21createdTimestampIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x58, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead23supportedPlatformsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xa8, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead9getMemberEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x70, 0x0);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator11getOnlineIdEv(void* out, const void* self) {
    return CopyOnlineId(out, self, 0x18);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator11getPlatformEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x30;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator14getCustomData1Ev(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x70;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator16customData1IsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x88, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V122PlayerSessionSpectator16getJoinTimestampEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x50;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V126PlayerSessionMemberForRead12playersIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x28, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V126PlayerSessionMemberForRead15spectatorsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V131JoinedPlayerSessionWithPlatform12getSessionIdEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x10;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V126PlayerSessionMemberForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V129GetPlayerSessionsResponseBodyEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V132RequestCreatePlayerSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V143GetUsersAccountIdPlayerSessionsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V155PatchPlayerSessionsSessionIdMembersAccountIdRequestBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V119PlayerSessionPlayerEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V122PlayerSessionSpectatorEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V131JoinedPlayerSessionWithPlatformEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V119PlayerSessionPlayerEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V122PlayerSessionSpectatorEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_15ProfanityFilter2V223FilterProfanityResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6BinaryEEC1ERKS5_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6BinaryEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_30CommunicationRestrictionStatus2V338CommunicationRestrictionStatusResponseEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS2_6StringEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}


bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V120GetOfferResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V121GetTicketResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V18LocationEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V18LocationEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19AttributeEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19SubmitterEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11Matchmaking2V19SubmitterEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V113PlayerForReadEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V113PlayerForReadEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V118PlayerForOfferReadEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V118PlayerForOfferReadEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V19AttributeEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11Matchmaking2V19AttributeEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEEdeEv(const void* self) {
    return ReadGuestObject<CommonConstIterator>(self, __func__).element;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEEneERKS9_(const void* self, const void* other) {
    return GuestConstIteratorNotEqual(self, other, __func__);
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEE3endEv(const void* self) {
    return CommonConstIterator(0, VectorIteratorElement(self, 1, sizeof(IntrusivePtr), true, __func__));
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11Matchmaking2V19AttributeEEEE5beginEv(const void* self) {
    return CommonConstIterator(0, VectorIteratorElement(self, 1, sizeof(IntrusivePtr), false, __func__));
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V113PlayerForReadEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11Matchmaking2V118PlayerForOfferReadEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi22sendGameSessionMessageEiRKNS4_33ParameterToSendGameSessionMessageERNS1_6Common11TransactionINS8_15DefaultResponseENS8_12IntrusivePtrINS8_18ResponseHeaderBaseEEEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi33ParameterToSendGameSessionMessage10initializeEPNS1_6Common10LibContextEPKcNS6_12IntrusivePtrINS3_50PostGameSessionsSessionIdSessionMessageRequestBodyEEE(void* self, const std::uint64_t* context, const char* sessionId, ...) {
    return InitializeParameter(self, context, sessionId != nullptr);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi33ParameterToSendGameSessionMessage9terminateEv(void* self) {
    return TerminateParameter(self);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi33ParameterToSendGameSessionMessageC1Ev(void* self) {
    ConstructParameter(self);
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V115GameSessionsApi33ParameterToSendGameSessionMessageD1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V124GameSessionMemberForRead10getPlayersEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x10, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V130MemberWithMultiPlatformFactory6createEPNS1_6Common10LibContextERKmPKcPNS5_12IntrusivePtrINS3_23MemberWithMultiPlatformEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBody14getInvitationsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x30, VectorReferenceCountOffset);
}

int APS5_VABI _ZN3sce2Np9CppWebApi14SessionManager2V157PostGameSessionsSessionIdSessionMessageRequestBodyFactory6createEPNS1_6Common10LibContextERKNS5_6VectorINS5_12IntrusivePtrINS3_23MemberWithMultiPlatformEEEEEPKcPNS9_INS3_50PostGameSessionsSessionIdSessionMessageRequestBodyEEE() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V123MemberWithMultiPlatformEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V123MemberWithMultiPlatformEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124GameSessionMemberForReadEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdSessionMessageRequestBodyEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, 0x00);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdSessionMessageRequestBodyEEC1Ev(IntrusivePtr* self) {
    GuestIntrusivePtrReset(self, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdSessionMessageRequestBodyEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V117GameSessionPlayerEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V111GameSessionEEEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEED2Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x00, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V111GameSessionEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V123MemberWithMultiPlatformEEEE8pushBackERKS8_(IntrusivePtr* self, const void* element) {
    return VectorPushBackIntrusivePtr(self, static_cast<const IntrusivePtr*>(element));
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V123MemberWithMultiPlatformEEEEC1EPNS2_10LibContextE(IntrusivePtr* self, void* libContext) {
    GuestIntrusivePtrInit(self, nullptr, nullptr, libContext, __func__);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V123MemberWithMultiPlatformEEEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, 0x30, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V114Representative11getPlatformEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x30);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer11getPlatformEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x30);
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer12getAccountIdEv(const void* self) {
    return ReadGuestField<std::uint64_t>(self, 0x10, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer12getJoinStateEv(const void* self) {
    return ReadGuestField<std::int32_t>(self, 0x78, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V117GameSessionPlayer14joinStateIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x7c, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead11memberIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x88, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead12getSessionIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x10);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead14sessionIdIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x30, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V118GameSessionForRead9getMemberEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x70, ReferenceCountOffset);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead12getSessionIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x10);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead19getJoinableUserTypeEv(const void* self) {
    return ReadGuestField<std::int32_t>(self, 0x134, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V120PlayerSessionForRead21joinableUserTypeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x138, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V124GameSessionMemberForRead12playersIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x28, __func__);
}

const CommonString* APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V131ResponsePlayerSessionInvitation15getInvitationIdEv(const void* self) {
    return reinterpret_cast<const CommonString*>(static_cast<const std::uint8_t*>(self) + 0x10);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBody16invitationsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x48, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V127GetGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V128PostGameSessionsResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_14SessionManager2V150PostGameSessionsSessionIdMemberPlayersResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11getResponseERS8_() {
    return SCE_NP_WEBAPI_ERROR_NOT_SIGNED_IN;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V124GameSessionMemberForReadEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_14SessionManager2V150PostPlayerSessionsSessionIdInvitationsResponseBodyEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V111GameSessionEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V113PlayerSessionEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V117GameSessionPlayerEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V118GameSessionForReadEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V120PlayerSessionForReadEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V118GameSessionForReadEEEE5emptyEv(const void* self) {
    return HostVectorSize(self, 24, __func__) == 0;
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V111GameSessionEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V113PlayerSessionEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V117GameSessionPlayerEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V120PlayerSessionForReadEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_14SessionManager2V131ResponsePlayerSessionInvitationEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

void APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends8setorderENS5_5OrderE(void* self, int value) {
    (void)self;
    (void)value;
}

void APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V110FriendsApi21ParameterToGetFriends9setfilterENS5_6FilterE(void* self, int value) {
    (void)self;
    (void)value;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V112BasicProfile10getAvatarsEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x70, VectorReferenceCountOffset);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi11UserProfile2V114PersonalDetail18getProfilePicturesEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0xb0, VectorReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V16AvatarEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V16AvatarEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEED1Ev(void* self) {
    (void)self;
    return 0;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEppEv(void* self) {
    auto* iterator = static_cast<CommonConstIterator*>(self);
    iterator->element = static_cast<std::uint8_t*>(iterator->element) + sizeof(IntrusivePtr);
    return iterator;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEED2Ev(void* self) {
    (void)self;
    return 0;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_11UserProfile2V124GetPublicProfileResponseEEENS4_INS2_18ResponseHeaderBaseEEEE6finishEv() {
    return TransactionNotStarted;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEE3endEv(void* out, void* self) {
    return HostVectorEnd(out, self, 1, sizeof(IntrusivePtr), __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEE5beginEv(void* out, void* self) {
    return HostVectorBegin(out, self, 1, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEEppEv(void* self) {
    return HostIteratorAdvance(self, sizeof(IntrusivePtr));
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile10getAboutMeEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x48;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile12aboutMeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x68, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V112BasicProfile12avatarsIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x88, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V114PersonalDetail20profilePicturesIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0xc8, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V118GetFriendsResponse13getNextOffsetEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x50, __func__);
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V118GetFriendsResponse17getTotalItemCountEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x48, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V124GetPublicProfileResponse17getPersonalDetailEv(void* out, const void* self) {
    return CopyMemberIntrusivePtr(out, self, 0x48, ReferenceCountOffset);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V124GetPublicProfileResponse19personalDetailIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x60, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V16Avatar6getUrlEv(const void* self) {
    return static_cast<const std::uint8_t*>(self) + 0x18;
}

std::uint32_t APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V16Avatar7getSizeEv(const void* self) {
    return ReadGuestField<std::uint32_t>(self, 0x10, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V16Avatar8urlIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x38, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi11UserProfile2V16Avatar9sizeIsSetEv(const void* self) {
    return ReadGuestBoolField(self, 0x14, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEdeEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V114PersonalDetailEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS1_11UserProfile2V16AvatarEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V16AvatarEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V16AvatarEEEEEEcvbEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrBool(self, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_11UserProfile2V16AvatarEEEEEEptEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEdeEv(const void* self) {
    return ReadGuestObject<CommonConstIterator>(self, __func__).element;
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common13ConstIteratorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEEneERKS9_(const void* self, const void* other) {
    return GuestConstIteratorNotEqual(self, other, __func__);
}

const void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V112BasicProfileEEEEixEm(const void* self, std::uint64_t index) {
    return HostVectorElement(const_cast<void*>(self), index, __func__);
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEE3endEv(const void* self) {
    return CommonConstIterator(0, VectorIteratorElement(self, 1, sizeof(IntrusivePtr), true, __func__));
}

CommonConstIterator APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V113BasicPresenceEEEE5beginEv(const void* self) {
    return CommonConstIterator(0, VectorIteratorElement(self, 1, sizeof(IntrusivePtr), false, __func__));
}

std::uint64_t APS5_VABI _ZNK3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEE4sizeEv(const void* self) {
    return HostVectorSize(self, 24, __func__);
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEEdeEv(const void* self) {
    return GuestIteratorElement(self, __func__);
}

bool APS5_VABI _ZNK3sce2Np9CppWebApi6Common8IteratorINS2_12IntrusivePtrINS1_11UserProfile2V16AvatarEEEEneERKS9_(const void* self, const void* other) {
    return HostIteratorNotEqual(self, other);
}

}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V15EntryEEC1ERS7_(IntrusivePtr* self, const IntrusivePtr* source) {
    CopyIntrusivePtr(self, source, ReferenceCountOffset);
}

void APS5_VABI _ZN3sce2Np9CppWebApi6Common12IntrusivePtrINS1_12Leaderboards2V15EntryEED1Ev(IntrusivePtr* self) {
    ReleaseIntrusivePtr(self, ReferenceCountOffset, __func__);
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE5abortEv() {
    return TransactionNotStarted;
}

int APS5_VABI _ZN3sce2Np9CppWebApi6Common15TransactionBaseINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE5abortEv() {
    return TransactionNotStarted;
}

void* APS5_VABI _ZN3sce2Np9CppWebApi6Common6VectorINS2_12IntrusivePtrINS1_12Leaderboards2V15EntryEEEEixEm(void* self, std::uint64_t index) {
    return HostVectorElement(self, index, __func__);
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_10Activities2V114UserActivities26GetUsersActivitiesResponseEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V122GetRankingResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V123RecordScoreResponseBodyEEENS4_INS6_9RecordApi26RecordScoreResponseHeadersEEEE11hasResponseEv() {
    return 0;
}

int APS5_VABI _ZNK3sce2Np9CppWebApi6Common11TransactionINS2_12IntrusivePtrINS1_12Leaderboards2V130GetBoardDefinitionResponseBodyEEENS4_INS2_18ResponseHeaderBaseEEEE11hasResponseEv() {
    return 0;
}

void* APS5_VABI _ZNK3sce2Np9CppWebApi6Common12IntrusivePtrINS2_6VectorINS3_INS1_12Leaderboards2V15EntryEEEEEE3getEv(const IntrusivePtr* self) {
    return GuestIntrusivePtrObject(self, __func__);
}
