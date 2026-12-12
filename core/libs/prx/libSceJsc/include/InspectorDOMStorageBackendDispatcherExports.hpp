#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceJsc/src/WtfStringAbi.hpp"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace Jsc::InspectorAbi {

enum class CommonErrorCode : std::int32_t {
    ParseError = 0,
    InvalidRequest = 1,
    MethodNotFound = 2,
    InvalidParams = 3,
    InternalError = 4,
    ServerError = 5,
};

enum class JsonValueType : std::int32_t {
    Null = 0,
    Boolean = 1,
    Double = 2,
    Integer = 3,
    String = 4,
    Object = 5,
    Array = 6,
};

struct JsonValue;
struct JsonObject;
struct JsonArray;
struct FrontendChannel;
struct DOMStorageBackendDispatcherHandler;

struct JsonValueVtable {
    void (APS5_VABI* completeDestructor)(JsonValue*);
    void (APS5_VABI* deletingDestructor)(JsonValue*);
};

union JsonValueData {
    bool boolean;
    double number;
    Jsc::WtfAbi::StringImpl* string;
    std::uint64_t bits;
};

struct JsonValue {
    const JsonValueVtable* vptr;
    unsigned refCount;
    JsonValueType valueType;
    JsonValueData data;
};

struct JsonString {
    Jsc::WtfAbi::StringImpl* impl;
};

template<typename TValue>
struct JsonRefPtr {
    TValue* ptr;
};

struct JsonKeyValuePair {
    JsonString key;
    JsonValue* value;
};

struct JsonObject {
    JsonValue base;
    JsonKeyValuePair* mapTable;
    JsonString* orderBuffer;
    unsigned orderCapacity;
    unsigned orderSize;
};

struct JsonArray {
    JsonValue base;
    JsonValue** elementsBuffer;
    unsigned elementsCapacity;
    unsigned elementsSize;
};

struct FrontendChannelVtable {
    void (APS5_VABI* completeDestructor)(FrontendChannel*);
    void (APS5_VABI* deletingDestructor)(FrontendChannel*);
    std::int32_t (APS5_VABI* connectionType)(const FrontendChannel*);
    void (APS5_VABI* sendMessageToFrontend)(FrontendChannel*, const JsonString*);
};

struct FrontendChannel {
    const FrontendChannelVtable* vtable;
};

struct FrontendRouter {
    unsigned refCount;
    FrontendChannel** buffer;
    unsigned capacity;
    unsigned size;
    FrontendChannel* inlineBuffer[2];
};

struct ProtocolErrorEntry {
    CommonErrorCode errorCode;
    JsonString message;
};

struct ProtocolErrorVector {
    ProtocolErrorEntry* buffer;
    unsigned capacity;
    unsigned size;
};

struct OptionalRequestId {
    bool hasValue;
    std::int64_t value;
};

struct BackendDispatcher {
    unsigned refCount;
    FrontendRouter* frontendRouter;
    void* dispatchersTable;
    ProtocolErrorVector protocolErrors;
    OptionalRequestId currentRequestId;
};

struct DOMStorageBackendDispatcherHandlerVtable {
    void (APS5_VABI* enable)(DOMStorageBackendDispatcherHandler*, JsonString*);
    void (APS5_VABI* disable)(DOMStorageBackendDispatcherHandler*, JsonString*);
    void (APS5_VABI* getDOMStorageItems)(DOMStorageBackendDispatcherHandler*, JsonString*, const JsonObject*, JsonRefPtr<JsonArray>*);
    void (APS5_VABI* setDOMStorageItem)(DOMStorageBackendDispatcherHandler*, JsonString*, const JsonObject*, const JsonString*, const JsonString*);
    void (APS5_VABI* removeDOMStorageItem)(DOMStorageBackendDispatcherHandler*, JsonString*, const JsonObject*, const JsonString*);
    void (APS5_VABI* clearDOMStorageItems)(DOMStorageBackendDispatcherHandler*, JsonString*, const JsonObject*);
    void (APS5_VABI* completeDestructor)(DOMStorageBackendDispatcherHandler*);
    void (APS5_VABI* deletingDestructor)(DOMStorageBackendDispatcherHandler*);
};

struct DOMStorageBackendDispatcherHandler {
    const DOMStorageBackendDispatcherHandlerVtable* vtable;
};

struct DOMStorageBackendDispatcher {
    const void* vtable;
    unsigned refCount;
    BackendDispatcher* backendDispatcher;
    DOMStorageBackendDispatcherHandler* agent;
};

static_assert(sizeof(CommonErrorCode) == 4);
static_assert(sizeof(JsonValueType) == 4);
static_assert(sizeof(JsonValueVtable) == 16);
static_assert(offsetof(JsonValueVtable, completeDestructor) == 0);
static_assert(offsetof(JsonValueVtable, deletingDestructor) == 8);
static_assert(sizeof(JsonValueData) == 8);
static_assert(alignof(JsonValueData) == 8);
static_assert(sizeof(JsonValue) == 24);
static_assert(alignof(JsonValue) == 8);
static_assert(offsetof(JsonValue, vptr) == 0);
static_assert(offsetof(JsonValue, refCount) == 8);
static_assert(offsetof(JsonValue, valueType) == 12);
static_assert(offsetof(JsonValue, data) == 16);
static_assert(sizeof(JsonString) == 8);
static_assert(offsetof(JsonString, impl) == 0);
static_assert(std::is_trivially_copyable_v<JsonString>);
static_assert(sizeof(JsonRefPtr<JsonObject>) == 8);
static_assert(offsetof(JsonRefPtr<JsonObject>, ptr) == 0);
static_assert(std::is_trivially_copyable_v<JsonRefPtr<JsonObject>>);
static_assert(sizeof(JsonRefPtr<JsonArray>) == 8);
static_assert(offsetof(JsonRefPtr<JsonArray>, ptr) == 0);
static_assert(std::is_trivially_copyable_v<JsonRefPtr<JsonArray>>);
static_assert(sizeof(JsonKeyValuePair) == 16);
static_assert(offsetof(JsonKeyValuePair, key) == 0);
static_assert(offsetof(JsonKeyValuePair, value) == 8);
static_assert(sizeof(JsonObject) == 48);
static_assert(alignof(JsonObject) == 8);
static_assert(offsetof(JsonObject, base) == 0);
static_assert(offsetof(JsonObject, mapTable) == 24);
static_assert(offsetof(JsonObject, orderBuffer) == 32);
static_assert(offsetof(JsonObject, orderCapacity) == 40);
static_assert(offsetof(JsonObject, orderSize) == 44);
static_assert(sizeof(JsonArray) == 40);
static_assert(alignof(JsonArray) == 8);
static_assert(offsetof(JsonArray, base) == 0);
static_assert(offsetof(JsonArray, elementsBuffer) == 24);
static_assert(offsetof(JsonArray, elementsCapacity) == 32);
static_assert(offsetof(JsonArray, elementsSize) == 36);
static_assert(sizeof(FrontendChannelVtable) == 32);
static_assert(offsetof(FrontendChannelVtable, completeDestructor) == 0);
static_assert(offsetof(FrontendChannelVtable, deletingDestructor) == 8);
static_assert(offsetof(FrontendChannelVtable, connectionType) == 16);
static_assert(offsetof(FrontendChannelVtable, sendMessageToFrontend) == 24);
static_assert(sizeof(FrontendChannel) == 8);
static_assert(offsetof(FrontendChannel, vtable) == 0);
static_assert(sizeof(FrontendRouter) == 40);
static_assert(alignof(FrontendRouter) == 8);
static_assert(offsetof(FrontendRouter, refCount) == 0);
static_assert(offsetof(FrontendRouter, buffer) == 8);
static_assert(offsetof(FrontendRouter, capacity) == 16);
static_assert(offsetof(FrontendRouter, size) == 20);
static_assert(offsetof(FrontendRouter, inlineBuffer) == 24);
static_assert(sizeof(ProtocolErrorEntry) == 16);
static_assert(alignof(ProtocolErrorEntry) == 8);
static_assert(offsetof(ProtocolErrorEntry, errorCode) == 0);
static_assert(offsetof(ProtocolErrorEntry, message) == 8);
static_assert(sizeof(ProtocolErrorVector) == 16);
static_assert(offsetof(ProtocolErrorVector, buffer) == 0);
static_assert(offsetof(ProtocolErrorVector, capacity) == 8);
static_assert(offsetof(ProtocolErrorVector, size) == 12);
static_assert(sizeof(OptionalRequestId) == 16);
static_assert(offsetof(OptionalRequestId, hasValue) == 0);
static_assert(offsetof(OptionalRequestId, value) == 8);
static_assert(sizeof(BackendDispatcher) == 56);
static_assert(alignof(BackendDispatcher) == 8);
static_assert(offsetof(BackendDispatcher, refCount) == 0);
static_assert(offsetof(BackendDispatcher, frontendRouter) == 8);
static_assert(offsetof(BackendDispatcher, dispatchersTable) == 16);
static_assert(offsetof(BackendDispatcher, protocolErrors) == 24);
static_assert(offsetof(BackendDispatcher, currentRequestId) == 40);
static_assert(sizeof(DOMStorageBackendDispatcherHandlerVtable) == 64);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, enable) == 0);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, disable) == 8);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, getDOMStorageItems) == 16);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, setDOMStorageItem) == 24);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, removeDOMStorageItem) == 32);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, clearDOMStorageItems) == 40);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, completeDestructor) == 48);
static_assert(offsetof(DOMStorageBackendDispatcherHandlerVtable, deletingDestructor) == 56);
static_assert(sizeof(DOMStorageBackendDispatcherHandler) == 8);
static_assert(offsetof(DOMStorageBackendDispatcherHandler, vtable) == 0);
static_assert(sizeof(DOMStorageBackendDispatcher) == 32);
static_assert(alignof(DOMStorageBackendDispatcher) == 8);
static_assert(offsetof(DOMStorageBackendDispatcher, vtable) == 0);
static_assert(offsetof(DOMStorageBackendDispatcher, refCount) == 8);
static_assert(offsetof(DOMStorageBackendDispatcher, backendDispatcher) == 16);
static_assert(offsetof(DOMStorageBackendDispatcher, agent) == 24);

} // namespace Jsc::InspectorAbi

extern "C" {

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);
void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);
void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);
void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher17setDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);
void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20removeDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);
void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    Jsc::InspectorAbi::DOMStorageBackendDispatcher* self, std::int64_t requestId, Jsc::InspectorAbi::JsonRefPtr<Jsc::InspectorAbi::JsonObject>* parameters);

}
