#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceJsc/libSceJsc.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

using Jsc::InspectorAbi::BackendDispatcher;
using Jsc::InspectorAbi::CommonErrorCode;
using Jsc::InspectorAbi::DOMStorageBackendDispatcher;
using Jsc::InspectorAbi::DOMStorageBackendDispatcherHandler;
using Jsc::InspectorAbi::DOMStorageBackendDispatcherHandlerVtable;
using Jsc::InspectorAbi::FrontendChannel;
using Jsc::InspectorAbi::FrontendChannelVtable;
using Jsc::InspectorAbi::FrontendRouter;
using Jsc::InspectorAbi::JsonArray;
using Jsc::InspectorAbi::JsonKeyValuePair;
using Jsc::InspectorAbi::JsonObject;
using Jsc::InspectorAbi::JsonRefPtr;
using Jsc::InspectorAbi::JsonString;
using Jsc::InspectorAbi::JsonValue;
using Jsc::InspectorAbi::JsonValueType;
using Jsc::InspectorAbi::JsonValueVtable;
using Jsc::InspectorAbi::ProtocolErrorEntry;
using Jsc::WtfAbi::PersistenceAllocator;
using Jsc::WtfAbi::StringImpl;
using Jsc::WtfAbi::StringImplFlag8Bit;

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "InspectorDOMStorageBackendDispatcher test failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

template<typename TFunction>
bool ThrowsInvalidArgument(TFunction function) {
    try {
        function();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

template<typename TFunction>
bool ThrowsLengthErrorContaining(TFunction function, const char* expectedSubstring) {
    try {
        function();
    } catch (const std::length_error& err) {
        return std::strstr(err.what(), expectedSubstring) != nullptr;
    }
    return false;
}

template<typename TFunction>
bool ThrowsLengthError(TFunction function) {
    try {
        function();
    } catch (const std::length_error&) {
        return true;
    }
    return false;
}

std::string ReadStringImpl(const StringImpl* impl) {
    if (!impl || impl->length == 0) return {};
    Require(impl->data != nullptr);
    if (impl->hashAndFlags & StringImplFlag8Bit) {
        return std::string(static_cast<const char*>(impl->data), impl->length);
    }
    std::string result;
    result.reserve(impl->length);
    const auto* units = static_cast<const char16_t*>(impl->data);
    for (unsigned i = 0; i < impl->length; ++i) {
        result.push_back(static_cast<char>(units[i] & 0xFFu));
    }
    return result;
}

StringImpl* Allocate8BitStringImpl(const std::string& text) {
    constexpr std::size_t charactersOffset = offsetof(StringImpl, hashAndFlags) + sizeof(StringImpl::hashAndFlags);
    const std::size_t size = std::max<std::size_t>(sizeof(StringImpl), charactersOffset + text.size());
    void* storage = malloc_nid_postfix(size);
    Require(storage != nullptr);
    auto* chars = static_cast<std::uint8_t*>(storage) + charactersOffset;
    auto* impl = new (storage) StringImpl{2u, static_cast<unsigned>(text.size()), chars, StringImplFlag8Bit};
    if (!text.empty()) std::memcpy(chars, text.data(), text.size());
    return impl;
}

StringImpl* Allocate16BitStringImpl(const std::u16string& text) {
    constexpr std::size_t charactersOffset = offsetof(StringImpl, hashAndFlags) + sizeof(StringImpl::hashAndFlags);
    const std::size_t bytes = text.size() * sizeof(char16_t);
    const std::size_t size = std::max<std::size_t>(sizeof(StringImpl), charactersOffset + bytes);
    void* storage = malloc_nid_postfix(size);
    Require(storage != nullptr);
    auto* chars = static_cast<std::uint8_t*>(storage) + charactersOffset;
    auto* impl = new (storage) StringImpl{2u, static_cast<unsigned>(text.size()), chars, 0u};
    if (bytes) std::memcpy(chars, text.data(), bytes);
    return impl;
}

void ReleaseStringImpl(StringImpl* impl) {
    if (!impl) return;
    if (impl->refCount & 1u) return;
    if (impl->refCount <= 2u) {
        free_nid_postfix(impl);
        return;
    }
    impl->refCount -= 2u;
}

struct Owned8BitString {
    std::string text;
    StringImpl impl{};

    explicit Owned8BitString(std::string value) : text(std::move(value)) {
        impl = {3u, static_cast<unsigned>(text.size()), text.data(), StringImplFlag8Bit};
    }
};

struct Owned16BitString {
    std::u16string text;
    StringImpl impl{};

    explicit Owned16BitString(std::u16string value) : text(std::move(value)) {
        impl = {3u, static_cast<unsigned>(text.size()), text.data(), 0u};
    }
};

std::atomic<int> deletedJsonValues{0};

void APS5_VABI TestValueCompleteDtor(JsonValue*) {}

void APS5_VABI TestValueDeletingDtor(JsonValue* value) {
    deletedJsonValues.fetch_add(1, std::memory_order_relaxed);
    if (!value) return;
    if (value->valueType == JsonValueType::String) {
        ReleaseStringImpl(value->data.string);
    } else if (value->valueType == JsonValueType::Array) {
        auto* arr = reinterpret_cast<JsonArray*>(value);
        for (unsigned i = 0; i < arr->elementsSize; ++i) {
            JsonValue* child = arr->elementsBuffer[i];
            if (child) {
                if (child->refCount <= 1u) {
                    child->vptr->deletingDestructor(child);
                } else {
                    --child->refCount;
                }
            }
        }
        if (arr->elementsBuffer) free_nid_postfix(arr->elementsBuffer);
    }
    free_nid_postfix(value);
}

const JsonValueVtable TestJsonVtable{&TestValueCompleteDtor, &TestValueDeletingDtor};

JsonValue* MakeHeapStringValue(StringImpl* impl) {
    auto* value = static_cast<JsonValue*>(malloc_nid_postfix(sizeof(JsonValue)));
    Require(value != nullptr);
    value->vptr = &TestJsonVtable;
    value->refCount = 1u;
    value->valueType = JsonValueType::String;
    value->data.string = impl;
    return value;
}

JsonArray* MakeHeapArray(const std::vector<JsonValue*>& items) {
    auto* arr = static_cast<JsonArray*>(malloc_nid_postfix(sizeof(JsonArray)));
    Require(arr != nullptr);
    arr->base.vptr = &TestJsonVtable;
    arr->base.refCount = 1u;
    arr->base.valueType = JsonValueType::Array;
    arr->base.data.bits = 0u;
    arr->elementsSize = static_cast<unsigned>(items.size());
    arr->elementsCapacity = static_cast<unsigned>(items.size());
    if (!items.empty()) {
        arr->elementsBuffer = static_cast<JsonValue**>(malloc_nid_postfix(items.size() * sizeof(JsonValue*)));
        Require(arr->elementsBuffer != nullptr);
        std::memcpy(arr->elementsBuffer, items.data(), items.size() * sizeof(JsonValue*));
    } else {
        arr->elementsBuffer = nullptr;
    }
    return arr;
}

struct TestJsonObjectBuilder {
    std::vector<unsigned> tableStorage;
    std::vector<JsonString> order;
    JsonObject object{};

    explicit TestJsonObjectBuilder(const std::vector<std::pair<StringImpl*, JsonValue*>>& entries) {
        unsigned tableSize = 8u;
        while (tableSize < entries.size() * 2u) tableSize *= 2u;
        const std::size_t metaWords = 4u;
        const std::size_t pairWords = (sizeof(JsonKeyValuePair) / sizeof(unsigned));
        tableStorage.assign(metaWords + tableSize * pairWords, 0u);
        tableStorage[0] = 0u;
        tableStorage[1] = static_cast<unsigned>(entries.size());
        tableStorage[2] = tableSize - 1u;
        tableStorage[3] = tableSize;
        auto* pairs = reinterpret_cast<JsonKeyValuePair*>(tableStorage.data() + metaWords);
        for (std::size_t i = 0; i < entries.size(); ++i) {
            pairs[i].key.impl = entries[i].first;
            pairs[i].value = entries[i].second;
            order.push_back(JsonString{entries[i].first});
        }
        object.base.vptr = &TestJsonVtable;
        object.base.refCount = 1u;
        object.base.valueType = JsonValueType::Object;
        object.base.data.bits = 0u;
        object.mapTable = pairs;
        object.orderBuffer = order.empty() ? nullptr : order.data();
        object.orderCapacity = static_cast<unsigned>(order.size());
        object.orderSize = static_cast<unsigned>(order.size());
    }
};

struct RecordingChannel {
    FrontendChannel base{};
    std::vector<std::string> messages;
    bool keepCopyRef = false;
    StringImpl* retainedImpl = nullptr;

    RecordingChannel();
    ~RecordingChannel() {
        ReleaseStringImpl(retainedImpl);
    }
};

void APS5_VABI ChannelDtor(FrontendChannel*) {}
std::int32_t APS5_VABI ChannelConnectionType(const FrontendChannel*) { return 1; }

void APS5_VABI ChannelSendMessage(FrontendChannel* self, const JsonString* message) {
    auto* channel = reinterpret_cast<RecordingChannel*>(self);
    Require(message != nullptr);
    channel->messages.push_back(ReadStringImpl(message->impl));
    if (channel->keepCopyRef && message->impl) {
        message->impl->refCount += 2u;
        ReleaseStringImpl(channel->retainedImpl);
        channel->retainedImpl = message->impl;
    }
}

const FrontendChannelVtable RecordingChannelVtable{&ChannelDtor, &ChannelDtor, &ChannelConnectionType, &ChannelSendMessage};

RecordingChannel::RecordingChannel() {
    base.vtable = &RecordingChannelVtable;
}

struct RecordingHandler {
    DOMStorageBackendDispatcherHandler base{};
    int enableCalls = 0;
    int disableCalls = 0;
    int getCalls = 0;
    int setCalls = 0;
    int removeCalls = 0;
    int clearCalls = 0;
    const JsonObject* lastStorageId = nullptr;
    std::string lastKey;
    std::string lastValue;
    std::string errorToReturn;
    bool returnEmptyErrorImpl = false;
    JsonArray* entriesToReturn = nullptr;

    RecordingHandler();
};

void SetHandlerError(RecordingHandler* handler, JsonString* error) {
    Require(error != nullptr);
    Require(error->impl == nullptr);
    if (!handler->errorToReturn.empty()) {
        error->impl = Allocate8BitStringImpl(handler->errorToReturn);
    } else if (handler->returnEmptyErrorImpl) {
        error->impl = Allocate8BitStringImpl("");
    }
}

void APS5_VABI HandlerEnable(DOMStorageBackendDispatcherHandler* self, JsonString* error) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->enableCalls;
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerDisable(DOMStorageBackendDispatcherHandler* self, JsonString* error) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->disableCalls;
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerGetDOMStorageItems(
    DOMStorageBackendDispatcherHandler* self, JsonString* error, const JsonObject* storageId, JsonRefPtr<JsonArray>* outEntries) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->getCalls;
    handler->lastStorageId = storageId;
    Require(outEntries != nullptr);
    Require(outEntries->ptr == nullptr);
    outEntries->ptr = handler->entriesToReturn;
    handler->entriesToReturn = nullptr;
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerSetDOMStorageItem(
    DOMStorageBackendDispatcherHandler* self, JsonString* error, const JsonObject* storageId, const JsonString* key, const JsonString* value) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->setCalls;
    handler->lastStorageId = storageId;
    Require(key != nullptr);
    Require(value != nullptr);
    handler->lastKey = ReadStringImpl(key->impl);
    handler->lastValue = ReadStringImpl(value->impl);
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerRemoveDOMStorageItem(
    DOMStorageBackendDispatcherHandler* self, JsonString* error, const JsonObject* storageId, const JsonString* key) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->removeCalls;
    handler->lastStorageId = storageId;
    Require(key != nullptr);
    handler->lastKey = ReadStringImpl(key->impl);
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerClearDOMStorageItems(
    DOMStorageBackendDispatcherHandler* self, JsonString* error, const JsonObject* storageId) {
    auto* handler = reinterpret_cast<RecordingHandler*>(self);
    ++handler->clearCalls;
    handler->lastStorageId = storageId;
    SetHandlerError(handler, error);
}

void APS5_VABI HandlerDtor(DOMStorageBackendDispatcherHandler*) {}

const DOMStorageBackendDispatcherHandlerVtable RecordingHandlerVtable{
    &HandlerEnable,
    &HandlerDisable,
    &HandlerGetDOMStorageItems,
    &HandlerSetDOMStorageItem,
    &HandlerRemoveDOMStorageItem,
    &HandlerClearDOMStorageItems,
    &HandlerDtor,
    &HandlerDtor,
};

RecordingHandler::RecordingHandler() {
    base.vtable = &RecordingHandlerVtable;
}

struct DispatcherFixture {
    RecordingChannel channel;
    FrontendRouter router{};
    BackendDispatcher backend{};
    RecordingHandler handler;
    DOMStorageBackendDispatcher dispatcher{};

    DispatcherFixture() {
        router.refCount = 1u;
        router.inlineBuffer[0] = &channel.base;
        router.inlineBuffer[1] = nullptr;
        router.buffer = router.inlineBuffer;
        router.capacity = 2u;
        router.size = 1u;

        backend.refCount = 1u;
        backend.frontendRouter = &router;
        backend.dispatchersTable = nullptr;
        backend.protocolErrors = {nullptr, 0u, 0u};
        backend.currentRequestId = {false, 0};

        dispatcher.vtable = nullptr;
        dispatcher.refCount = 1u;
        dispatcher.backendDispatcher = &backend;
        dispatcher.agent = &handler.base;
    }

    ~DispatcherFixture() {
        ClearErrors();
    }

    void ClearErrors() {
        for (unsigned i = 0; i < backend.protocolErrors.size; ++i) {
            ReleaseStringImpl(backend.protocolErrors.buffer[i].message.impl);
        }
        if (backend.protocolErrors.buffer) {
            free_nid_postfix(backend.protocolErrors.buffer);
        }
        backend.protocolErrors = {nullptr, 0u, 0u};
    }

    std::vector<std::pair<CommonErrorCode, std::string>> Errors() const {
        std::vector<std::pair<CommonErrorCode, std::string>> out;
        for (unsigned i = 0; i < backend.protocolErrors.size; ++i) {
            const auto& entry = backend.protocolErrors.buffer[i];
            out.emplace_back(entry.errorCode, ReadStringImpl(entry.message.impl));
        }
        return out;
    }
};

struct UnreadablePage {
    void* address = nullptr;
    std::size_t size = 0;

    UnreadablePage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        size = info.dwPageSize ? info.dwPageSize : 4096u;
        address = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
#else
        const long pageSize = sysconf(_SC_PAGESIZE);
        size = pageSize > 0 ? static_cast<std::size_t>(pageSize) : 4096u;
        void* mapped = mmap(nullptr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        address = mapped == MAP_FAILED ? nullptr : mapped;
#endif
        Require(address != nullptr);
    }

    ~UnreadablePage() {
        if (!address) return;
#ifdef _WIN32
        VirtualFree(address, 0, MEM_RELEASE);
#else
        munmap(address, size);
#endif
    }
};

std::atomic<int> customAllocCount{0};
std::atomic<int> customFreeCount{0};

void* CustomFastMalloc(std::size_t size) {
    customAllocCount.fetch_add(1, std::memory_order_relaxed);
    return malloc_nid_postfix(size);
}

void CustomFastFree(void* ptr) {
    customFreeCount.fetch_add(1, std::memory_order_relaxed);
    free_nid_postfix(ptr);
}

constexpr PersistenceAllocator CustomAllocator{&CustomFastMalloc, &CustomFastFree};

void TestTailAllocatedStringImpl() {
    StringImpl* empty8 = Allocate8BitStringImpl("");
    Require(empty8 != nullptr);
    Require(empty8->length == 0u);
    Require((empty8->hashAndFlags & StringImplFlag8Bit) != 0u);
    ReleaseStringImpl(empty8);

    StringImpl* short8 = Allocate8BitStringImpl("abcd");
    Require(short8 != nullptr);
    Require(short8->length == 4u);
    Require((short8->hashAndFlags & StringImplFlag8Bit) != 0u);
    Require(ReadStringImpl(short8) == "abcd");
    ReleaseStringImpl(short8);

    StringImpl* long8 = Allocate8BitStringImpl("storage disabled failed");
    Require(long8 != nullptr);
    Require(long8->length == 23u);
    Require((long8->hashAndFlags & StringImplFlag8Bit) != 0u);
    Require(ReadStringImpl(long8) == "storage disabled failed");
    ReleaseStringImpl(long8);

    StringImpl* empty16 = Allocate16BitStringImpl(u"");
    Require(empty16 != nullptr);
    Require(empty16->length == 0u);
    Require((empty16->hashAndFlags & StringImplFlag8Bit) == 0u);
    ReleaseStringImpl(empty16);

    const std::u16string expected16{static_cast<char16_t>(0x1234), static_cast<char16_t>(0x5678), u'z'};
    StringImpl* wide16 = Allocate16BitStringImpl(expected16);
    Require(wide16 != nullptr);
    Require(wide16->length == 3u);
    Require((wide16->hashAndFlags & StringImplFlag8Bit) == 0u);
    const auto* units = static_cast<const char16_t*>(wide16->data);
    Require(units[0] == static_cast<char16_t>(0x1234));
    Require(units[1] == static_cast<char16_t>(0x5678));
    Require(units[2] == u'z');
    ReleaseStringImpl(wide16);
}

void TestEnableAndDisable() {
    DispatcherFixture fixture;
    RecordingChannel secondChannel;
    secondChannel.keepCopyRef = true;
    fixture.router.inlineBuffer[1] = &secondChannel.base;
    fixture.router.size = 2u;

    JsonRefPtr<JsonObject> nullParams{nullptr};
    _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 42, &nullParams);
    Require(fixture.handler.enableCalls == 1);
    Require(fixture.backend.protocolErrors.size == 0);
    Require(fixture.channel.messages.size() == 1);
    Require(fixture.channel.messages[0] == "{\"result\":{},\"id\":42}");
    Require(secondChannel.messages.size() == 1);
    Require(secondChannel.messages[0] == "{\"result\":{},\"id\":42}");
    Require(secondChannel.retainedImpl != nullptr);
    Require(secondChannel.retainedImpl->refCount == 2u);
    Require(ReadStringImpl(secondChannel.retainedImpl) == "{\"result\":{},\"id\":42}");

    fixture.handler.returnEmptyErrorImpl = true;
    _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, -7, nullptr);
    Require(fixture.handler.disableCalls == 1);
    Require(fixture.backend.protocolErrors.size == 0);
    Require(fixture.channel.messages.size() == 2);
    Require(fixture.channel.messages[1] == "{\"result\":{},\"id\":-7}");

    fixture.handler.returnEmptyErrorImpl = false;
    fixture.handler.errorToReturn = "storage disabled failed";
    _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 99, &nullParams);
    Require(fixture.handler.disableCalls == 2);
    Require(fixture.channel.messages.size() == 2);
    const auto errors = fixture.Errors();
    Require(errors.size() == 1);
    Require(errors[0].first == CommonErrorCode::ServerError);
    Require(errors[0].second == "storage disabled failed");
}

void TestGetDOMStorageItems() {
    DispatcherFixture fixture;
    Owned8BitString kStorageId("storageId");
    TestJsonObjectBuilder storageIdObj({});
    TestJsonObjectBuilder paramsObj({{&kStorageId.impl, &storageIdObj.object.base}});
    JsonRefPtr<JsonObject> paramsRef{&paramsObj.object};

    JsonArray* item0 = MakeHeapArray({
        MakeHeapStringValue(Allocate8BitStringImpl("alpha")),
        MakeHeapStringValue(Allocate8BitStringImpl("one\"two\\three\n<>\x01")),
    });
    JsonArray* item1 = MakeHeapArray({
        MakeHeapStringValue(Allocate16BitStringImpl(u"beta")),
        MakeHeapStringValue(Allocate16BitStringImpl(std::u16string{u'x', static_cast<char16_t>(0x00E9)})),
    });
    fixture.handler.entriesToReturn = MakeHeapArray({&item0->base, &item1->base});
    deletedJsonValues.store(0, std::memory_order_relaxed);

    _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 1001, &paramsRef);
    Require(fixture.handler.getCalls == 1);
    Require(fixture.handler.lastStorageId == &storageIdObj.object);
    Require(storageIdObj.object.base.refCount == 1u);
    Require(deletedJsonValues.load(std::memory_order_relaxed) == 7);
    Require(fixture.backend.protocolErrors.size == 0);
    Require(fixture.channel.messages.size() == 1);
    Require(fixture.channel.messages[0] ==
            "{\"result\":{\"entries\":[[\"alpha\",\"one\\\"two\\\\three\\n\\u003C\\u003E\\u0001\"],[\"beta\",\"x\\u00E9\"]]},\"id\":1001}");

    fixture.handler.entriesToReturn = MakeHeapArray({});
    fixture.handler.errorToReturn = "No storage for given storageId";
    deletedJsonValues.store(0, std::memory_order_relaxed);
    _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 1002, &paramsRef);
    Require(fixture.handler.getCalls == 2);
    Require(deletedJsonValues.load(std::memory_order_relaxed) == 1);
    Require(fixture.channel.messages.size() == 1);
    const auto errors = fixture.Errors();
    Require(errors.size() == 1);
    Require(errors[0].first == CommonErrorCode::ServerError);
    Require(errors[0].second == "No storage for given storageId");

    fixture.ClearErrors();
    fixture.handler.errorToReturn.clear();
    fixture.handler.entriesToReturn = nullptr;
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 1003, &paramsRef);
    }));
}

void TestSetRemoveClearDOMStorageItems() {
    DispatcherFixture fixture;
    Owned8BitString kStorageId("storageId");
    Owned16BitString kKey(u"key");
    Owned8BitString kValue("value");
    Owned8BitString keyText("theme");
    Owned16BitString valueText(u"dark");

    JsonValue keyVal{&TestJsonVtable, 1u, JsonValueType::String, {.string = &keyText.impl}};
    JsonValue valVal{&TestJsonVtable, 1u, JsonValueType::String, {.string = &valueText.impl}};
    TestJsonObjectBuilder storageIdObj({});
    TestJsonObjectBuilder paramsObj({
        {&kStorageId.impl, &storageIdObj.object.base},
        {&kKey.impl, &keyVal},
        {&kValue.impl, &valVal},
    });
    JsonRefPtr<JsonObject> paramsRef{&paramsObj.object};

    _ZN9Inspector27DOMStorageBackendDispatcher17setDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 7, &paramsRef);
    Require(fixture.handler.setCalls == 1);
    Require(fixture.handler.lastStorageId == &storageIdObj.object);
    Require(fixture.handler.lastKey == "theme");
    Require(fixture.handler.lastValue == "dark");
    Require(fixture.channel.messages.size() == 1);
    Require(fixture.channel.messages[0] == "{\"result\":{},\"id\":7}");

    fixture.handler.lastStorageId = nullptr;
    fixture.handler.lastKey.clear();
    _ZN9Inspector27DOMStorageBackendDispatcher20removeDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 8, &paramsRef);
    Require(fixture.handler.removeCalls == 1);
    Require(fixture.handler.lastStorageId == &storageIdObj.object);
    Require(fixture.handler.lastKey == "theme");
    Require(fixture.channel.messages.size() == 2);
    Require(fixture.channel.messages[1] == "{\"result\":{},\"id\":8}");

    fixture.handler.lastStorageId = nullptr;
    _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 9, &paramsRef);
    Require(fixture.handler.clearCalls == 1);
    Require(fixture.handler.lastStorageId == &storageIdObj.object);
    Require(fixture.channel.messages.size() == 3);
    Require(fixture.channel.messages[2] == "{\"result\":{},\"id\":9}");
}

void TestMissingAndInvalidParameters() {
    DispatcherFixture fixture;
    JsonRefPtr<JsonObject> nullParams{nullptr};

    _ZN9Inspector27DOMStorageBackendDispatcher17setDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 11, &nullParams);
    Require(fixture.handler.setCalls == 0);
    Require(fixture.channel.messages.empty());
    {
        const auto errors = fixture.Errors();
        Require(errors.size() == 4);
        Require(errors[0] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("'params' object must contain required parameter 'storageId' with type 'Object'.")));
        Require(errors[1] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("'params' object must contain required parameter 'key' with type 'String'.")));
        Require(errors[2] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("'params' object must contain required parameter 'value' with type 'String'.")));
        Require(errors[3] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Some arguments of method 'DOMStorage.setDOMStorageItem' can't be processed")));
    }

    fixture.ClearErrors();
    Owned8BitString kStorageId("storageId");
    Owned8BitString kKey("key");
    JsonValue wrongStorageId{&TestJsonVtable, 1u, JsonValueType::Integer, {.number = 123.0}};
    TestJsonObjectBuilder badParams({{&kStorageId.impl, &wrongStorageId}});
    JsonRefPtr<JsonObject> badParamsRef{&badParams.object};

    _ZN9Inspector27DOMStorageBackendDispatcher20removeDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 12, &badParamsRef);
    Require(fixture.handler.removeCalls == 0);
    {
        const auto errors = fixture.Errors();
        Require(errors.size() == 3);
        Require(errors[0] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Parameter 'storageId' has wrong type. It must be 'Object'.")));
        Require(errors[1] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Parameter 'key' with type 'String' was not found.")));
        Require(errors[2] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Some arguments of method 'DOMStorage.removeDOMStorageItem' can't be processed")));
    }

    fixture.ClearErrors();
    TestJsonObjectBuilder emptyParams({});
    JsonRefPtr<JsonObject> emptyParamsRef{&emptyParams.object};
    _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
        &fixture.dispatcher, 13, &emptyParamsRef);
    Require(fixture.handler.clearCalls == 0);
    {
        const auto errors = fixture.Errors();
        Require(errors.size() == 2);
        Require(errors[0] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Parameter 'storageId' with type 'Object' was not found.")));
        Require(errors[1] == std::make_pair(CommonErrorCode::InvalidParams,
            std::string("Some arguments of method 'DOMStorage.clearDOMStorageItems' can't be processed")));
    }

    fixture.ClearErrors();
    for (int i = 0; i < 10; ++i) {
        _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 100 + i, &nullParams);
    }
    Require(fixture.backend.protocolErrors.size == 20u);
    Require(fixture.backend.protocolErrors.capacity >= 20u);
}

void TestRegisteredFastMallocAndNullUnreadablePointers() {
    customAllocCount.store(0, std::memory_order_relaxed);
    customFreeCount.store(0, std::memory_order_relaxed);
    RegisterPersistenceAllocator_nid_no_patch(&CustomAllocator);
    {
        DispatcherFixture fixture;
        JsonRefPtr<JsonObject> nullParams{nullptr};
        _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 55, &nullParams);
        Require(customAllocCount.load(std::memory_order_relaxed) >= 1);
        Require(customFreeCount.load(std::memory_order_relaxed) >= 1);
    }
    RegisterPersistenceAllocator_nid_no_patch(nullptr);

    UnreadablePage guard;
    DispatcherFixture fixture;
    JsonRefPtr<JsonObject> nullParams{nullptr};

    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            nullptr, 1, &nullParams);
    }));
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            static_cast<DOMStorageBackendDispatcher*>(guard.address), 1, &nullParams);
    }));
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 1, nullptr);
    }));
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 1, static_cast<JsonRefPtr<JsonObject>*>(guard.address));
    }));

    JsonRefPtr<JsonObject> badObjectRef{static_cast<JsonObject*>(guard.address)};
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 1, &badObjectRef);
    }));

    DOMStorageBackendDispatcher badAgent = fixture.dispatcher;
    badAgent.agent = nullptr;
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &badAgent, 1, &nullParams);
    }));

    DOMStorageBackendDispatcher badBackend = fixture.dispatcher;
    badBackend.backendDispatcher = static_cast<BackendDispatcher*>(guard.address);
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &badBackend, 1, &nullParams);
    }));

    fixture.backend.frontendRouter = static_cast<FrontendRouter*>(guard.address);
    Require(ThrowsInvalidArgument([&] {
        _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 1, &nullParams);
    }));
}

struct GuardedTrailingPage {
    void* base = nullptr;
    std::size_t pageSize = 0;

    GuardedTrailingPage() {
#ifdef _WIN32
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        pageSize = info.dwPageSize ? info.dwPageSize : 4096u;
        base = VirtualAlloc(nullptr, pageSize * 2u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Require(base != nullptr);
        DWORD oldProtect = 0;
        Require(VirtualProtect(static_cast<std::uint8_t*>(base) + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
#else
        const long size = sysconf(_SC_PAGESIZE);
        pageSize = size > 0 ? static_cast<std::size_t>(size) : 4096u;
        void* mapped = mmap(nullptr, pageSize * 2u, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        base = mapped == MAP_FAILED ? nullptr : mapped;
        Require(base != nullptr);
        Require(mprotect(static_cast<std::uint8_t*>(base) + pageSize, pageSize, PROT_NONE) == 0);
#endif
    }

    ~GuardedTrailingPage() {
        if (!base) return;
#ifdef _WIN32
        VirtualFree(base, 0, MEM_RELEASE);
#else
        munmap(base, pageSize * 2u);
#endif
    }

    std::uint8_t* GuardStart() const {
        return static_cast<std::uint8_t*>(base) + pageSize;
    }
};

const JsonValueVtable StaticJsonVtable{&TestValueCompleteDtor, &TestValueCompleteDtor};

void TestBudgetAndReadabilityPreflights() {
    UnreadablePage guard;
    GuardedTrailingPage guardedTable;

    {
        DispatcherFixture fixture;
        unsigned tableMetadata[4]{0u, 0u, 131071u, 131072u};
        JsonObject oversizedTableObj{};
        oversizedTableObj.base.vptr = &StaticJsonVtable;
        oversizedTableObj.base.refCount = 2u;
        oversizedTableObj.base.valueType = JsonValueType::Object;
        oversizedTableObj.mapTable = reinterpret_cast<JsonKeyValuePair*>(tableMetadata + 4);
        JsonRefPtr<JsonObject> paramsRef{&oversizedTableObj};
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2001, &paramsRef);
        }));
    }

    {
        DispatcherFixture fixture;
        auto* metadataPtr = reinterpret_cast<unsigned*>(guardedTable.GuardStart() - 4u * sizeof(unsigned));
        metadataPtr[0] = 0u;
        metadataPtr[1] = 0u;
        metadataPtr[2] = 32767u;
        metadataPtr[3] = 32768u;
        JsonObject unreadableTableObj{};
        unreadableTableObj.base.vptr = &StaticJsonVtable;
        unreadableTableObj.base.refCount = 2u;
        unreadableTableObj.base.valueType = JsonValueType::Object;
        unreadableTableObj.mapTable = reinterpret_cast<JsonKeyValuePair*>(guardedTable.GuardStart());
        JsonRefPtr<JsonObject> paramsRef{&unreadableTableObj};
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2002, &paramsRef);
        }));
    }

    {
        DispatcherFixture fixture;
        Owned8BitString kStorageId("storageId");
        TestJsonObjectBuilder storageIdObj({});
        TestJsonObjectBuilder paramsObj({{&kStorageId.impl, &storageIdObj.object.base}});
        JsonRefPtr<JsonObject> paramsRef{&paramsObj.object};

        JsonArray oversizedArray{};
        oversizedArray.base.vptr = &StaticJsonVtable;
        oversizedArray.base.refCount = 2u;
        oversizedArray.base.valueType = JsonValueType::Array;
        oversizedArray.elementsBuffer = static_cast<JsonValue**>(guard.address);
        oversizedArray.elementsCapacity = 65537u;
        oversizedArray.elementsSize = 65537u;
        fixture.handler.entriesToReturn = &oversizedArray;
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2003, &paramsRef);
        }));

        JsonArray unreadableArray{};
        unreadableArray.base.vptr = &StaticJsonVtable;
        unreadableArray.base.refCount = 2u;
        unreadableArray.base.valueType = JsonValueType::Array;
        unreadableArray.elementsBuffer = static_cast<JsonValue**>(guard.address);
        unreadableArray.elementsCapacity = 16384u;
        unreadableArray.elementsSize = 16384u;
        fixture.handler.entriesToReturn = &unreadableArray;
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2004, &paramsRef);
        }));

        JsonObject oversizedOrderObj{};
        oversizedOrderObj.base.vptr = &StaticJsonVtable;
        oversizedOrderObj.base.refCount = 2u;
        oversizedOrderObj.base.valueType = JsonValueType::Object;
        oversizedOrderObj.orderBuffer = static_cast<JsonString*>(guard.address);
        oversizedOrderObj.orderCapacity = 32769u;
        oversizedOrderObj.orderSize = 32769u;
        JsonValue* oversizedOrderElems[1]{&oversizedOrderObj.base};
        JsonArray outerOversizedOrder{};
        outerOversizedOrder.base.vptr = &StaticJsonVtable;
        outerOversizedOrder.base.refCount = 2u;
        outerOversizedOrder.base.valueType = JsonValueType::Array;
        outerOversizedOrder.elementsBuffer = oversizedOrderElems;
        outerOversizedOrder.elementsCapacity = 1u;
        outerOversizedOrder.elementsSize = 1u;
        fixture.handler.entriesToReturn = &outerOversizedOrder;
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2005, &paramsRef);
        }));

        JsonObject unreadableOrderObj{};
        unreadableOrderObj.base.vptr = &StaticJsonVtable;
        unreadableOrderObj.base.refCount = 2u;
        unreadableOrderObj.base.valueType = JsonValueType::Object;
        unreadableOrderObj.orderBuffer = static_cast<JsonString*>(guard.address);
        unreadableOrderObj.orderCapacity = 16384u;
        unreadableOrderObj.orderSize = 16384u;
        JsonValue* unreadableOrderElems[1]{&unreadableOrderObj.base};
        JsonArray outerUnreadableOrder{};
        outerUnreadableOrder.base.vptr = &StaticJsonVtable;
        outerUnreadableOrder.base.refCount = 2u;
        outerUnreadableOrder.base.valueType = JsonValueType::Array;
        outerUnreadableOrder.elementsBuffer = unreadableOrderElems;
        outerUnreadableOrder.elementsCapacity = 1u;
        outerUnreadableOrder.elementsSize = 1u;
        fixture.handler.entriesToReturn = &outerUnreadableOrder;
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2006, &paramsRef);
        }));

        StringImpl oversizedString{3u, 1u * 1024u * 1024u + 1u, guard.address, StringImplFlag8Bit};
        JsonValue oversizedStringVal{&StaticJsonVtable, 2u, JsonValueType::String, {.string = &oversizedString}};
        JsonValue* oversizedStringElems[1]{&oversizedStringVal};
        JsonArray outerOversizedString{};
        outerOversizedString.base.vptr = &StaticJsonVtable;
        outerOversizedString.base.refCount = 2u;
        outerOversizedString.base.valueType = JsonValueType::Array;
        outerOversizedString.elementsBuffer = oversizedStringElems;
        outerOversizedString.elementsCapacity = 1u;
        outerOversizedString.elementsSize = 1u;
        fixture.handler.entriesToReturn = &outerOversizedString;
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2007, &paramsRef);
        }));

        StringImpl unreadableString{3u, 65536u, guard.address, StringImplFlag8Bit};
        JsonValue unreadableStringVal{&StaticJsonVtable, 2u, JsonValueType::String, {.string = &unreadableString}};
        JsonValue* unreadableStringElems[1]{&unreadableStringVal};
        JsonArray outerUnreadableString{};
        outerUnreadableString.base.vptr = &StaticJsonVtable;
        outerUnreadableString.base.refCount = 2u;
        outerUnreadableString.base.valueType = JsonValueType::Array;
        outerUnreadableString.elementsBuffer = unreadableStringElems;
        outerUnreadableString.elementsCapacity = 1u;
        outerUnreadableString.elementsSize = 1u;
        fixture.handler.entriesToReturn = &outerUnreadableString;
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2008, &paramsRef);
        }));

        constexpr std::size_t dagDepth = 17u;
        JsonArray dagNodes[dagDepth]{};
        JsonValue* dagChildren[dagDepth][2]{};
        JsonValue leafVal{&StaticJsonVtable, 2u, JsonValueType::Null, {.bits = 0u}};
        for (std::size_t i = 0; i < dagDepth; ++i) {
            JsonValue* child = (i + 1u < dagDepth) ? &dagNodes[i + 1u].base : &leafVal;
            dagChildren[i][0] = child;
            dagChildren[i][1] = child;
            dagNodes[i].base.vptr = &StaticJsonVtable;
            dagNodes[i].base.refCount = 2u;
            dagNodes[i].base.valueType = JsonValueType::Array;
            dagNodes[i].elementsBuffer = dagChildren[i];
            dagNodes[i].elementsCapacity = 2u;
            dagNodes[i].elementsSize = 2u;
        }
        fixture.handler.entriesToReturn = &dagNodes[0];
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2009, &paramsRef);
        }));

        Owned8BitString escapingChunk(std::string(100u * 1024u, '\x01'));
        JsonValue escapingVal{&StaticJsonVtable, 2u, JsonValueType::String, {.string = &escapingChunk.impl}};
        std::vector<JsonValue*> escapingElems(20u, &escapingVal);
        JsonArray escapingArray{};
        escapingArray.base.vptr = &StaticJsonVtable;
        escapingArray.base.refCount = 2u;
        escapingArray.base.valueType = JsonValueType::Array;
        escapingArray.elementsBuffer = escapingElems.data();
        escapingArray.elementsCapacity = static_cast<unsigned>(escapingElems.size());
        escapingArray.elementsSize = static_cast<unsigned>(escapingElems.size());
        fixture.handler.entriesToReturn = &escapingArray;
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2010, &paramsRef);
        }));

        Owned16BitString oneMegUtf16String(std::u16string(1u * 1024u * 1024u, u'a'));
        JsonValue oneMegVal{&StaticJsonVtable, 2u, JsonValueType::String, {.string = &oneMegUtf16String.impl}};
        std::vector<JsonValue*> hostBudgetElems(5u, &oneMegVal);
        JsonArray hostBudgetArray{};
        hostBudgetArray.base.vptr = &StaticJsonVtable;
        hostBudgetArray.base.refCount = 2u;
        hostBudgetArray.base.valueType = JsonValueType::Array;
        hostBudgetArray.elementsBuffer = hostBudgetElems.data();
        hostBudgetArray.elementsCapacity = static_cast<unsigned>(hostBudgetElems.size());
        hostBudgetArray.elementsSize = static_cast<unsigned>(hostBudgetElems.size());
        fixture.handler.entriesToReturn = &hostBudgetArray;
        Require(ThrowsLengthErrorContaining([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2011, &paramsRef);
        }, "host memory budget"));

        Owned8BitString orderKey8("alpha");
        Owned16BitString bucketKey16(u"alpha");
        Owned8BitString distinctVal("ok");
        JsonValue distinctJsonVal{&StaticJsonVtable, 2u, JsonValueType::String, {.string = &distinctVal.impl}};
        TestJsonObjectBuilder distinctKeyObj({{&bucketKey16.impl, &distinctJsonVal}});
        distinctKeyObj.order[0].impl = &orderKey8.impl;
        JsonValue* distinctObjElems[1]{&distinctKeyObj.object.base};
        JsonArray distinctObjArray{};
        distinctObjArray.base.vptr = &StaticJsonVtable;
        distinctObjArray.base.refCount = 2u;
        distinctObjArray.base.valueType = JsonValueType::Array;
        distinctObjArray.elementsBuffer = distinctObjElems;
        distinctObjArray.elementsCapacity = 1u;
        distinctObjArray.elementsSize = 1u;
        fixture.handler.entriesToReturn = &distinctObjArray;
        fixture.channel.messages.clear();
        _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
            &fixture.dispatcher, 2016, &paramsRef);
        Require(fixture.channel.messages.size() == 1u);
        Require(fixture.channel.messages[0] == "{\"result\":{\"entries\":[{\"alpha\":\"ok\"}]},\"id\":2016}");
    }

    {
        DispatcherFixture fixture;
        JsonRefPtr<JsonObject> nullParams{nullptr};
        fixture.router.buffer = static_cast<FrontendChannel**>(guard.address);
        fixture.router.capacity = 257u;
        fixture.router.size = 257u;
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2012, &nullParams);
        }));

        fixture.router.capacity = 256u;
        fixture.router.size = 256u;
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2013, &nullParams);
        }));
    }

    {
        DispatcherFixture fixture;
        JsonRefPtr<JsonObject> nullParams{nullptr};
        fixture.handler.errorToReturn = "boom";
        fixture.backend.protocolErrors = {static_cast<ProtocolErrorEntry*>(guard.address), 4096u, 4096u};
        Require(ThrowsLengthError([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2014, &nullParams);
        }));

        fixture.backend.protocolErrors = {static_cast<ProtocolErrorEntry*>(guard.address), 16u, 16u};
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2015, &nullParams);
        }));
        fixture.backend.protocolErrors = {nullptr, 0u, 0u};
    }

    {
        GuardedTrailingPage roPage;
        auto* roBackend = static_cast<BackendDispatcher*>(roPage.base);
        DispatcherFixture fixture;
        JsonRefPtr<JsonObject> nullParams{nullptr};
        *roBackend = fixture.backend;
        roBackend->protocolErrors = {nullptr, 0u, 0u};
        fixture.dispatcher.backendDispatcher = roBackend;
#ifdef _WIN32
        DWORD oldProtect = 0;
        Require(VirtualProtect(roPage.base, roPage.pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(roPage.base, roPage.pageSize, PROT_READ) == 0);
#endif
        customAllocCount.store(0, std::memory_order_relaxed);
        customFreeCount.store(0, std::memory_order_relaxed);
        RegisterPersistenceAllocator_nid_no_patch(&CustomAllocator);
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2017, &nullParams);
        }));
        RegisterPersistenceAllocator_nid_no_patch(nullptr);
        Require(customAllocCount.load(std::memory_order_relaxed) == 2);
        Require(customFreeCount.load(std::memory_order_relaxed) == 2);

#ifdef _WIN32
        Require(VirtualProtect(roPage.base, roPage.pageSize, PAGE_READWRITE, &oldProtect) != 0);
#else
        Require(mprotect(roPage.base, roPage.pageSize, PROT_READ | PROT_WRITE) == 0);
#endif
        ProtocolErrorEntry writableSlots[4]{};
        roBackend->protocolErrors = {writableSlots, 4u, 0u};
#ifdef _WIN32
        Require(VirtualProtect(roPage.base, roPage.pageSize, PAGE_READONLY, &oldProtect) != 0);
#else
        Require(mprotect(roPage.base, roPage.pageSize, PROT_READ) == 0);
#endif
        customAllocCount.store(0, std::memory_order_relaxed);
        customFreeCount.store(0, std::memory_order_relaxed);
        RegisterPersistenceAllocator_nid_no_patch(&CustomAllocator);
        Require(ThrowsInvalidArgument([&] {
            _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
                &fixture.dispatcher, 2018, &nullParams);
        }));
        RegisterPersistenceAllocator_nid_no_patch(nullptr);
        Require(customAllocCount.load(std::memory_order_relaxed) == 1);
        Require(customFreeCount.load(std::memory_order_relaxed) == 1);
    }
}

} // namespace

int main() {
    ApplicationHeapInitialize_nid_no_patch(ApplicationEmptyProcessParameters_nid_no_patch());
    TestTailAllocatedStringImpl();
    TestEnableAndDisable();
    TestGetDOMStorageItems();
    TestSetRemoveClearDOMStorageItems();
    TestMissingAndInvalidParameters();
    TestRegisteredFastMallocAndNullUnreadablePointers();
    TestBudgetAndReadabilityPreflights();
    std::puts("Inspector DOMStorageBackendDispatcher tests passed");
    return 0;
}
