/*
 * Copyright (C) 2013-2017 Apple Inc. All Rights Reserved.
 * Copyright (C) 2011 The Chromium Authors. All rights reserved.
 * Copyright (C) 2014 University of Washington. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY APPLE INC. ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL APPLE INC. OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * Derived from Source/JavaScriptCore/inspector/InspectorBackendDispatcher.cpp@c55364d53f971f63a709976f168d932d558b8909
 * Derived from Source/JavaScriptCore/inspector/scripts/codegen/generate_cpp_backend_dispatcher_implementation.py@c55364d53f971f63a709976f168d932d558b8909
 */

/*
 * Copyright (C) 2010 Google Inc. All rights reserved.
 * Copyright (C) 2014 University of Washington. All rights reserved.
 * Copyright (C) 2017-2019 Apple Inc. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *     * Redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following disclaimer
 * in the documentation and/or other materials provided with the
 * distribution.
 *     * Neither the name of Google Inc. nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * Derived from Source/WTF/wtf/JSONValues.cpp@c55364d53f971f63a709976f168d932d558b8909
 */

#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestPtr.hpp"
#include "prx/libSceJsc/include/InspectorDOMStorageBackendDispatcherExports.hpp"
#include "prx/libSceJsc/src/WtfFastMalloc.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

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
using Jsc::WtfAbi::StringImpl;
using Jsc::WtfAbi::StringImplFlag8Bit;

constexpr unsigned StringImplRefCountIncrement = 2u;
constexpr unsigned StringImplStaticFlag = 1u;
constexpr unsigned VectorMinCapacity = 16u;
constexpr std::size_t ProtocolErrorMaxCapacity = std::numeric_limits<unsigned>::max() / sizeof(ProtocolErrorEntry);
constexpr int JsonMaxDepth = 1000;
constexpr std::size_t HashTableMetadataWords = 4u;
constexpr std::size_t HashTableMetadataBytes = HashTableMetadataWords * sizeof(unsigned);
constexpr std::size_t HashTableSizeWordIndex = 3u;
constexpr std::size_t HashTableMaskWordIndex = 2u;
constexpr unsigned MaxObjectTableSize = 65536u;
constexpr unsigned MaxObjectOrderSize = 32768u;
constexpr unsigned MaxArrayElements = 65536u;
constexpr unsigned MaxStringLength = 1u * 1024u * 1024u;
constexpr unsigned MaxFrontendChannels = 256u;
constexpr unsigned MaxProtocolErrors = 4096u;
constexpr std::size_t MaxCallHostBytes = 8u * 1024u * 1024u;
constexpr std::size_t MaxCallJsonNodes = 65536u;
constexpr std::size_t MaxCallSerializedBytes = 8u * 1024u * 1024u;
constexpr unsigned StringCopyChunkUnits = 1024u;

struct CallBudget {
    std::size_t hostBytes = 0;
    std::size_t jsonNodes = 0;
    std::size_t serializedBytes = 0;

    void ConsumeHostBytes(std::size_t bytes, const char* function) {
        if (bytes > MaxCallHostBytes - hostBytes) {
            throw std::length_error(std::string(function) + ": per-call host memory budget exceeded");
        }
        hostBytes += bytes;
    }

    void ConsumeJsonNode(const char* function) {
        if (jsonNodes >= MaxCallJsonNodes) {
            throw std::length_error(std::string(function) + ": per-call JSON node budget exceeded");
        }
        ++jsonNodes;
    }

    void ConsumeSerializedBytes(std::size_t bytes, const char* function) {
        if (bytes > MaxCallSerializedBytes - serializedBytes) {
            throw std::length_error(std::string(function) + ": per-call serialized output budget exceeded");
        }
        serializedBytes += bytes;
    }
};

void RequireGuestReadable(const void* address, std::size_t bytes, const char* function, const char* what) {
    if (bytes == 0) return;
    if (!address || !GuestReadable_nid_no_patch(address, bytes)) {
        throw std::invalid_argument(std::string(function) + ": unreadable " + what);
    }
}

template<typename TValue>
std::vector<TValue> ReadGuestArray(
    const void* address, unsigned count, unsigned maxCount, CallBudget& budget, const char* function, const char* what) {
    if (count > maxCount) {
        throw std::length_error(std::string(function) + ": " + what + " exceeds per-call limit");
    }
    if (count == 0) return {};
    if (static_cast<std::size_t>(count) > std::numeric_limits<std::size_t>::max() / sizeof(TValue)) {
        throw std::length_error(std::string(function) + ": " + what + " size overflow");
    }
    const std::size_t byteCount = static_cast<std::size_t>(count) * sizeof(TValue);
    RequireGuestReadable(address, byteCount, function, what);
    budget.ConsumeHostBytes(byteCount, function);
    std::vector<TValue> values(count);
    if (!GuestPtr<TValue>(address).CopyIn(values.data(), count)) {
        throw std::invalid_argument(std::string(function) + ": unreadable " + what);
    }
    return values;
}

void PushOutput(std::string& output, char ch, CallBudget& budget, const char* function) {
    budget.ConsumeSerializedBytes(1u, function);
    output.push_back(ch);
}

void AppendOutput(std::string& output, std::string_view text, CallBudget& budget, const char* function) {
    budget.ConsumeSerializedBytes(text.size(), function);
    output.append(text);
}

void* AllocateGuest(std::size_t size) {
    const auto* allocator = Jsc::WtfAbi::RegisteredFastMalloc();
    void* memory = (allocator && allocator->allocate && allocator->deallocate) ? allocator->allocate(size) : malloc_nid_postfix(size);
    if (!memory) throw std::bad_alloc();
    return memory;
}

void FreeGuest(void* ptr) {
    if (!ptr) return;
    const auto* allocator = Jsc::WtfAbi::RegisteredFastMalloc();
    if (allocator && allocator->allocate && allocator->deallocate) {
        allocator->deallocate(ptr);
        return;
    }
    free_nid_postfix(ptr);
}

template<typename TValue>
TValue ReadGuest(const TValue* address, const char* function, const char* what) {
    TValue value{};
    if (!GuestPtr<TValue>(address).CopyIn(value)) {
        throw std::invalid_argument(std::string(function) + ": invalid " + what);
    }
    return value;
}

template<typename TValue>
void WriteGuest(TValue* address, const TValue& value, const char* function, const char* what) {
    if (!GuestPtr<TValue>(address).CopyOut(value)) {
        throw std::invalid_argument(std::string(function) + ": unwritable " + what);
    }
}

void RefStringImpl(StringImpl* impl, const char* function) {
    if (!impl) return;
    unsigned refCount = ReadGuest(&impl->refCount, function, "StringImpl refCount");
    refCount += StringImplRefCountIncrement;
    WriteGuest(&impl->refCount, refCount, function, "StringImpl refCount");
}

void DerefStringImpl(StringImpl* impl) {
    if (!impl) return;
    unsigned refCount = 0;
    if (!GuestPtr<unsigned>(&impl->refCount).CopyIn(refCount)) return;
    if (refCount & StringImplStaticFlag) return;
    if (refCount <= StringImplRefCountIncrement) {
        FreeGuest(impl);
        return;
    }
    refCount -= StringImplRefCountIncrement;
    GuestPtr<unsigned>(&impl->refCount).CopyOut(refCount);
}

void RefJsonValue(JsonValue* value, const char* function) {
    if (!value) return;
    unsigned refCount = ReadGuest(&value->refCount, function, "JSON::Value refCount");
    ++refCount;
    WriteGuest(&value->refCount, refCount, function, "JSON::Value refCount");
}

void DerefJsonValue(JsonValue* value) {
    if (!value) return;
    JsonValue local{};
    if (!GuestPtr<JsonValue>(value).CopyIn(local)) return;
    if (local.refCount <= 1u) {
        JsonValueVtable vtable{};
        if (local.vptr && GuestPtr<JsonValueVtable>(local.vptr).CopyIn(vtable) && vtable.deletingDestructor) {
            vtable.deletingDestructor(value);
        }
        return;
    }
    unsigned nextCount = local.refCount - 1u;
    GuestPtr<unsigned>(&value->refCount).CopyOut(nextCount);
}

struct ScopedStringRef {
    StringImpl* impl = nullptr;

    ScopedStringRef() = default;
    explicit ScopedStringRef(StringImpl* ptr) : impl(ptr) {}
    ScopedStringRef(const ScopedStringRef&) = delete;
    ScopedStringRef& operator=(const ScopedStringRef&) = delete;
    ~ScopedStringRef() {
        DerefStringImpl(impl);
    }

    StringImpl* Release() {
        StringImpl* ptr = impl;
        impl = nullptr;
        return ptr;
    }
};

struct ScopedJsonValueRef {
    JsonValue* value = nullptr;

    ScopedJsonValueRef() = default;
    explicit ScopedJsonValueRef(JsonValue* ptr) : value(ptr) {}
    ScopedJsonValueRef(const ScopedJsonValueRef&) = delete;
    ScopedJsonValueRef& operator=(const ScopedJsonValueRef&) = delete;
    ~ScopedJsonValueRef() {
        DerefJsonValue(value);
    }
};

StringImpl* CreateGuest8BitString(std::string_view text) {
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
        throw std::length_error("Inspector::DOMStorageBackendDispatcher: string length overflow");
    }
    constexpr std::size_t charactersOffset = offsetof(StringImpl, hashAndFlags) + sizeof(StringImpl::hashAndFlags);
    const std::size_t allocationSize = std::max<std::size_t>(sizeof(StringImpl), charactersOffset + text.size());
    void* storage = AllocateGuest(allocationSize);
    auto* characters = static_cast<std::uint8_t*>(storage) + charactersOffset;
    StringImpl header{StringImplRefCountIncrement, static_cast<unsigned>(text.size()), characters, StringImplFlag8Bit};
    if (!GuestPtr<StringImpl>(storage).CopyOut(header) || (text.size() && !GuestBytes(characters).CopyOut(text.data(), text.size()))) {
        FreeGuest(storage);
        throw std::runtime_error("Inspector::DOMStorageBackendDispatcher: failed to initialize StringImpl");
    }
    return static_cast<StringImpl*>(storage);
}

bool StringImplEqualsAscii(const StringImpl* implPtr, std::string_view expected, CallBudget& budget, const char* function) {
    if (!implPtr) return false;
    const StringImpl impl = ReadGuest(implPtr, function, "StringImpl");
    if (impl.length != expected.size()) return false;
    if (impl.length == 0) return true;
    if (!impl.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
    if (impl.length > MaxStringLength) {
        throw std::length_error(std::string(function) + ": StringImpl length exceeds per-call limit");
    }
    const bool is8Bit = (impl.hashAndFlags & StringImplFlag8Bit) != 0;
    const std::size_t byteCount = static_cast<std::size_t>(impl.length) * (is8Bit ? 1u : sizeof(char16_t));
    RequireGuestReadable(impl.data, byteCount, function, is8Bit ? "8-bit StringImpl characters" : "16-bit StringImpl characters");
    budget.ConsumeHostBytes(byteCount, function);
    const auto* base = static_cast<const std::uint8_t*>(impl.data);
    for (unsigned offset = 0; offset < impl.length;) {
        const unsigned chunk = std::min(impl.length - offset, StringCopyChunkUnits);
        if (is8Bit) {
            char buffer[StringCopyChunkUnits];
            if (!GuestBytes(base + offset).CopyIn(buffer, chunk)) {
                throw std::invalid_argument(std::string(function) + ": unreadable 8-bit StringImpl characters");
            }
            if (std::memcmp(buffer, expected.data() + offset, chunk) != 0) return false;
        } else {
            char16_t buffer[StringCopyChunkUnits];
            if (!GuestPtr<char16_t>(base + static_cast<std::size_t>(offset) * sizeof(char16_t)).CopyIn(buffer, chunk)) {
                throw std::invalid_argument(std::string(function) + ": unreadable 16-bit StringImpl characters");
            }
            for (unsigned i = 0; i < chunk; ++i) {
                if (buffer[i] != static_cast<unsigned char>(expected[offset + i])) return false;
            }
        }
        offset += chunk;
    }
    return true;
}

bool StringImplEquals(const StringImpl* aPtr, const StringImpl* bPtr, CallBudget& budget, const char* function) {
    if (aPtr == bPtr) return true;
    if (!aPtr || !bPtr) return false;
    const StringImpl a = ReadGuest(aPtr, function, "StringImpl");
    const StringImpl b = ReadGuest(bPtr, function, "StringImpl");
    if (a.length != b.length) return false;
    if (a.length == 0) return true;
    if (!a.data || !b.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
    if (a.length > MaxStringLength) {
        throw std::length_error(std::string(function) + ": StringImpl length exceeds per-call limit");
    }
    const bool a8 = (a.hashAndFlags & StringImplFlag8Bit) != 0;
    const bool b8 = (b.hashAndFlags & StringImplFlag8Bit) != 0;
    const std::size_t bytesA = static_cast<std::size_t>(a.length) * (a8 ? 1u : sizeof(char16_t));
    const std::size_t bytesB = static_cast<std::size_t>(b.length) * (b8 ? 1u : sizeof(char16_t));
    RequireGuestReadable(a.data, bytesA, function, "StringImpl data");
    RequireGuestReadable(b.data, bytesB, function, "StringImpl data");
    budget.ConsumeHostBytes(bytesA, function);
    budget.ConsumeHostBytes(bytesB, function);
    const auto* baseA = static_cast<const std::uint8_t*>(a.data);
    const auto* baseB = static_cast<const std::uint8_t*>(b.data);
    for (unsigned offset = 0; offset < a.length;) {
        const unsigned chunk = std::min(a.length - offset, StringCopyChunkUnits);
        if (a8 && b8) {
            std::uint8_t bufA[StringCopyChunkUnits];
            std::uint8_t bufB[StringCopyChunkUnits];
            if (!GuestBytes(baseA + offset).CopyIn(bufA, chunk) || !GuestBytes(baseB + offset).CopyIn(bufB, chunk)) {
                throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
            }
            if (std::memcmp(bufA, bufB, chunk) != 0) return false;
        } else {
            char16_t bufA[StringCopyChunkUnits];
            char16_t bufB[StringCopyChunkUnits];
            if (a8) {
                std::uint8_t tmp[StringCopyChunkUnits];
                if (!GuestBytes(baseA + offset).CopyIn(tmp, chunk)) {
                    throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
                }
                for (unsigned i = 0; i < chunk; ++i) bufA[i] = tmp[i];
            } else if (!GuestPtr<char16_t>(baseA + static_cast<std::size_t>(offset) * sizeof(char16_t)).CopyIn(bufA, chunk)) {
                throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
            }
            if (b8) {
                std::uint8_t tmp[StringCopyChunkUnits];
                if (!GuestBytes(baseB + offset).CopyIn(tmp, chunk)) {
                    throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
                }
                for (unsigned i = 0; i < chunk; ++i) bufB[i] = tmp[i];
            } else if (!GuestPtr<char16_t>(baseB + static_cast<std::size_t>(offset) * sizeof(char16_t)).CopyIn(bufB, chunk)) {
                throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
            }
            if (std::memcmp(bufA, bufB, static_cast<std::size_t>(chunk) * sizeof(char16_t)) != 0) return false;
        }
        offset += chunk;
    }
    return true;
}

StringImpl* DeletedKeySentinel() {
    return reinterpret_cast<StringImpl*>(~std::uintptr_t(0));
}

std::vector<JsonKeyValuePair> ReadObjectBuckets(const JsonObject& object, CallBudget& budget, const char* function) {
    if (!object.mapTable) return {};
    const auto tableAddress = reinterpret_cast<std::uintptr_t>(object.mapTable);
    if (tableAddress < HashTableMetadataBytes) {
        throw std::invalid_argument(std::string(function) + ": invalid JSON::Object map table");
    }
    unsigned metadata[HashTableMetadataWords]{};
    const auto* metadataPtr = reinterpret_cast<const unsigned*>(tableAddress - HashTableMetadataBytes);
    if (!GuestPtr<unsigned>(metadataPtr).CopyIn(metadata, HashTableMetadataWords)) {
        throw std::invalid_argument(std::string(function) + ": unreadable JSON::Object map metadata");
    }
    const unsigned tableSize = metadata[HashTableSizeWordIndex];
    const unsigned tableSizeMask = metadata[HashTableMaskWordIndex];
    if (tableSize == 0 || (tableSize & (tableSize - 1u)) != 0 || tableSizeMask != tableSize - 1u) {
        throw std::invalid_argument(std::string(function) + ": corrupt JSON::Object map metadata");
    }
    return ReadGuestArray<JsonKeyValuePair>(
        object.mapTable, tableSize, MaxObjectTableSize, budget, function, "JSON::Object map buckets");
}

bool FindObjectProperty(
    const JsonObject* objectPtr, std::string_view name, JsonValue*& outValue, CallBudget& budget, const char* function) {
    outValue = nullptr;
    if (!objectPtr) return false;
    const JsonObject object = ReadGuest(objectPtr, function, "JSON::Object");
    const std::vector<JsonKeyValuePair> buckets = ReadObjectBuckets(object, budget, function);
    for (const JsonKeyValuePair& bucket : buckets) {
        StringImpl* key = bucket.key.impl;
        if (!key || key == DeletedKeySentinel()) continue;
        if (StringImplEqualsAscii(key, name, budget, function)) {
            outValue = bucket.value;
            return true;
        }
    }
    return false;
}

bool FindBucketPropertyByString(
    const std::vector<JsonKeyValuePair>& buckets, const StringImpl* keyPtr, JsonValue*& outValue, CallBudget& budget, const char* function) {
    outValue = nullptr;
    if (!keyPtr) return false;
    for (const JsonKeyValuePair& bucket : buckets) {
        StringImpl* bucketKey = bucket.key.impl;
        if (!bucketKey || bucketKey == DeletedKeySentinel()) continue;
        if (StringImplEquals(bucketKey, keyPtr, budget, function)) {
            outValue = bucket.value;
            return true;
        }
    }
    return false;
}

bool HasProtocolErrors(const BackendDispatcher* backendPtr, const char* function) {
    const BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    return backend.protocolErrors.size > 0;
}

void ReportProtocolErrorOwned(
    BackendDispatcher* backendPtr, CommonErrorCode errorCode, ScopedStringRef& ownedMessage, CallBudget& budget, const char* function) {
    BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    auto& errors = backend.protocolErrors;
    if (errors.size > errors.capacity || (errors.size && !errors.buffer)) {
        throw std::invalid_argument(std::string(function) + ": corrupt BackendDispatcher protocolErrors vector");
    }
    if (errors.size >= MaxProtocolErrors) {
        throw std::length_error(std::string(function) + ": BackendDispatcher protocolErrors exceeds per-call limit");
    }
    if (errors.size == errors.capacity) {
        const std::size_t grown = static_cast<std::size_t>(errors.capacity) + static_cast<std::size_t>(errors.capacity) / 4u + 1u;
        const std::size_t minimum = std::max<std::size_t>(grown, VectorMinCapacity);
        const std::size_t needed = static_cast<std::size_t>(errors.size) + 1u;
        const std::size_t newCapacity = std::min<std::size_t>(std::max(minimum, needed), MaxProtocolErrors);
        if (newCapacity > ProtocolErrorMaxCapacity) {
            throw std::length_error(std::string(function) + ": BackendDispatcher protocolErrors overflow");
        }
        std::vector<ProtocolErrorEntry> existing;
        if (errors.size > 0) {
            existing = ReadGuestArray<ProtocolErrorEntry>(
                errors.buffer, errors.size, MaxProtocolErrors, budget, function, "BackendDispatcher protocolErrors");
        }
        auto* newBuffer = static_cast<ProtocolErrorEntry*>(AllocateGuest(newCapacity * sizeof(ProtocolErrorEntry)));
        if (!existing.empty() && !GuestPtr<ProtocolErrorEntry>(newBuffer).CopyOut(existing.data(), existing.size())) {
            FreeGuest(newBuffer);
            throw std::invalid_argument(std::string(function) + ": failed to grow BackendDispatcher protocolErrors");
        }
        ProtocolErrorEntry* oldBuffer = errors.buffer;
        errors.buffer = newBuffer;
        errors.capacity = static_cast<unsigned>(newCapacity);
        WriteGuest(&backendPtr->protocolErrors, errors, function, "BackendDispatcher protocolErrors");
        if (oldBuffer) FreeGuest(oldBuffer);
    }
    ProtocolErrorEntry entry{errorCode, JsonString{ownedMessage.impl}};
    WriteGuest(errors.buffer + errors.size, entry, function, "BackendDispatcher protocolErrors entry");
    ownedMessage.Release();
    errors.size += 1u;
    WriteGuest(&backendPtr->protocolErrors.size, errors.size, function, "BackendDispatcher protocolErrors size");
}

void ReportProtocolErrorText(
    BackendDispatcher* backendPtr, CommonErrorCode errorCode, std::string_view message, CallBudget& budget, const char* function) {
    ScopedStringRef owned(CreateGuest8BitString(message));
    ReportProtocolErrorOwned(backendPtr, errorCode, owned, budget, function);
}

JsonObject* GetRequiredObject(
    BackendDispatcher* backendPtr, const JsonObject* params, std::string_view name, CallBudget& budget, const char* function) {
    if (!params) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "'params' object must contain required parameter '" + std::string(name) + "' with type 'Object'.", budget, function);
        return nullptr;
    }
    JsonValue* valuePtr = nullptr;
    if (!FindObjectProperty(params, name, valuePtr, budget, function)) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' with type 'Object' was not found.", budget, function);
        return nullptr;
    }
    if (!valuePtr) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'Object'.", budget, function);
        return nullptr;
    }
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    if (value.valueType != JsonValueType::Object) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'Object'.", budget, function);
        return nullptr;
    }
    auto* objectPtr = reinterpret_cast<JsonObject*>(valuePtr);
    (void)ReadGuest(objectPtr, function, "JSON::Object");
    return objectPtr;
}

StringImpl* GetRequiredString(
    BackendDispatcher* backendPtr, const JsonObject* params, std::string_view name, CallBudget& budget, const char* function) {
    if (!params) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "'params' object must contain required parameter '" + std::string(name) + "' with type 'String'.", budget, function);
        return nullptr;
    }
    JsonValue* valuePtr = nullptr;
    if (!FindObjectProperty(params, name, valuePtr, budget, function)) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' with type 'String' was not found.", budget, function);
        return nullptr;
    }
    if (!valuePtr) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'String'.", budget, function);
        return nullptr;
    }
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    if (value.valueType != JsonValueType::String) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'String'.", budget, function);
        return nullptr;
    }
    if (value.data.string) {
        (void)ReadGuest(value.data.string, function, "StringImpl");
        RefStringImpl(value.data.string, function);
    }
    return value.data.string;
}

char HexDigit(unsigned nibble) {
    return "0123456789ABCDEF"[nibble & 0xFu];
}

void AppendEscapedStringImpl(std::string& output, const StringImpl* implPtr, CallBudget& budget, const char* function) {
    PushOutput(output, '"', budget, function);
    if (implPtr) {
        const StringImpl impl = ReadGuest(implPtr, function, "StringImpl");
        if (impl.length > 0) {
            if (!impl.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
            if (impl.length > MaxStringLength) {
                throw std::length_error(std::string(function) + ": StringImpl length exceeds per-call limit");
            }
            const bool is8Bit = (impl.hashAndFlags & StringImplFlag8Bit) != 0;
            const std::size_t byteCount = static_cast<std::size_t>(impl.length) * (is8Bit ? 1u : sizeof(char16_t));
            RequireGuestReadable(impl.data, byteCount, function, is8Bit ? "8-bit StringImpl data" : "16-bit StringImpl data");
            budget.ConsumeHostBytes(byteCount, function);
            const auto* base = static_cast<const std::uint8_t*>(impl.data);
            for (unsigned offset = 0; offset < impl.length;) {
                const unsigned chunk = std::min(impl.length - offset, StringCopyChunkUnits);
                char16_t codeUnits[StringCopyChunkUnits];
                if (is8Bit) {
                    std::uint8_t bytes[StringCopyChunkUnits];
                    if (!GuestBytes(base + offset).CopyIn(bytes, chunk)) {
                        throw std::invalid_argument(std::string(function) + ": unreadable 8-bit StringImpl data");
                    }
                    for (unsigned i = 0; i < chunk; ++i) codeUnits[i] = bytes[i];
                } else {
                    if (!GuestPtr<char16_t>(base + static_cast<std::size_t>(offset) * sizeof(char16_t)).CopyIn(codeUnits, chunk)) {
                        throw std::invalid_argument(std::string(function) + ": unreadable 16-bit StringImpl data");
                    }
                }
                for (unsigned i = 0; i < chunk; ++i) {
                    const char16_t codeUnit = codeUnits[i];
                    switch (codeUnit) {
                    case '\b':
                        AppendOutput(output, "\\b", budget, function);
                        continue;
                    case '\f':
                        AppendOutput(output, "\\f", budget, function);
                        continue;
                    case '\n':
                        AppendOutput(output, "\\n", budget, function);
                        continue;
                    case '\r':
                        AppendOutput(output, "\\r", budget, function);
                        continue;
                    case '\t':
                        AppendOutput(output, "\\t", budget, function);
                        continue;
                    case '\\':
                        AppendOutput(output, "\\\\", budget, function);
                        continue;
                    case '"':
                        AppendOutput(output, "\\\"", budget, function);
                        continue;
                    }
                    if (codeUnit >= 32 && codeUnit < 127 && codeUnit != '<' && codeUnit != '>') {
                        PushOutput(output, static_cast<char>(codeUnit), budget, function);
                        continue;
                    }
                    const char escaped[] = {'\\', 'u', HexDigit(codeUnit >> 12), HexDigit(codeUnit >> 8), HexDigit(codeUnit >> 4), HexDigit(codeUnit)};
                    AppendOutput(output, std::string_view(escaped, sizeof(escaped)), budget, function);
                }
                offset += chunk;
            }
        }
    }
    PushOutput(output, '"', budget, function);
}

void AppendJsonNumber(std::string& output, double number, CallBudget& budget, const char* function) {
    if (!std::isfinite(number)) {
        AppendOutput(output, "null", budget, function);
        return;
    }
    if (number == 0.0) {
        PushOutput(output, '0', budget, function);
        return;
    }
    const double truncated = std::trunc(number);
    if (truncated == number && number >= -9007199254740992.0 && number <= 9007199254740992.0) {
        AppendOutput(output, std::to_string(static_cast<std::int64_t>(truncated)), budget, function);
        return;
    }
    char buffer[64]{};
    const int written = std::snprintf(buffer, sizeof(buffer), "%.17g", number);
    if (written <= 0) {
        AppendOutput(output, "null", budget, function);
        return;
    }
    AppendOutput(output, std::string_view(buffer, static_cast<std::size_t>(written)), budget, function);
}

void SerializeJsonValue(std::string& output, const JsonValue* valuePtr, int depth, CallBudget& budget, const char* function) {
    if (depth > JsonMaxDepth) {
        throw std::invalid_argument(std::string(function) + ": JSON nesting depth exceeded");
    }
    budget.ConsumeJsonNode(function);
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    switch (value.valueType) {
    case JsonValueType::Null:
        AppendOutput(output, "null", budget, function);
        return;
    case JsonValueType::Boolean:
        AppendOutput(output, value.data.boolean ? "true" : "false", budget, function);
        return;
    case JsonValueType::Double:
    case JsonValueType::Integer:
        AppendJsonNumber(output, value.data.number, budget, function);
        return;
    case JsonValueType::String:
        AppendEscapedStringImpl(output, value.data.string, budget, function);
        return;
    case JsonValueType::Array: {
        const JsonArray array = ReadGuest(reinterpret_cast<const JsonArray*>(valuePtr), function, "JSON::Array");
        if (array.elementsSize > array.elementsCapacity || (array.elementsSize && !array.elementsBuffer)) {
            throw std::invalid_argument(std::string(function) + ": invalid JSON::Array storage");
        }
        PushOutput(output, '[', budget, function);
        if (array.elementsSize > 0) {
            const std::vector<JsonValue*> elements = ReadGuestArray<JsonValue*>(
                array.elementsBuffer, array.elementsSize, MaxArrayElements, budget, function, "JSON::Array elements");
            for (unsigned i = 0; i < array.elementsSize; ++i) {
                if (i) PushOutput(output, ',', budget, function);
                SerializeJsonValue(output, elements[i], depth + 1, budget, function);
            }
        }
        PushOutput(output, ']', budget, function);
        return;
    }
    case JsonValueType::Object: {
        const JsonObject object = ReadGuest(reinterpret_cast<const JsonObject*>(valuePtr), function, "JSON::Object");
        if (object.orderSize > object.orderCapacity || (object.orderSize && !object.orderBuffer)) {
            throw std::invalid_argument(std::string(function) + ": invalid JSON::Object order storage");
        }
        PushOutput(output, '{', budget, function);
        if (object.orderSize > 0) {
            const std::vector<JsonString> keys = ReadGuestArray<JsonString>(
                object.orderBuffer, object.orderSize, MaxObjectOrderSize, budget, function, "JSON::Object order keys");
            const std::vector<JsonKeyValuePair> buckets = ReadObjectBuckets(object, budget, function);
            for (unsigned i = 0; i < object.orderSize; ++i) {
                if (i) PushOutput(output, ',', budget, function);
                AppendEscapedStringImpl(output, keys[i].impl, budget, function);
                PushOutput(output, ':', budget, function);
                JsonValue* propValue = nullptr;
                if (!FindBucketPropertyByString(buckets, keys[i].impl, propValue, budget, function)) {
                    throw std::invalid_argument(std::string(function) + ": missing JSON::Object property for order key");
                }
                SerializeJsonValue(output, propValue, depth + 1, budget, function);
            }
        }
        PushOutput(output, '}', budget, function);
        return;
    }
    }
    throw std::invalid_argument(std::string(function) + ": unknown JSON::Value type");
}

void SendResponseJson(
    BackendDispatcher* backendPtr, std::int64_t requestId, std::string_view resultJson, CallBudget& budget, const char* function) {
    const BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    const FrontendRouter router = ReadGuest(backend.frontendRouter, function, "FrontendRouter");
    if (router.size > router.capacity || (router.size && !router.buffer)) {
        throw std::invalid_argument(std::string(function) + ": invalid FrontendRouter connections");
    }
    const std::vector<FrontendChannel*> channels = ReadGuestArray<FrontendChannel*>(
        router.buffer, router.size, MaxFrontendChannels, budget, function, "FrontendRouter channel buffer");
    std::vector<void (APS5_VABI*)(FrontendChannel*, const JsonString*)> callbacks;
    callbacks.reserve(channels.size());
    for (FrontendChannel* channelPtr : channels) {
        const FrontendChannel channel = ReadGuest(channelPtr, function, "FrontendChannel");
        const FrontendChannelVtable vtable = ReadGuest(channel.vtable, function, "FrontendChannel vtable");
        if (!vtable.sendMessageToFrontend) {
            throw std::invalid_argument(std::string(function) + ": null FrontendChannel::sendMessageToFrontend");
        }
        callbacks.push_back(vtable.sendMessageToFrontend);
    }

    const std::string requestIdText = std::to_string(requestId);
    constexpr std::string_view prefix = "{\"result\":";
    constexpr std::string_view middle = ",\"id\":";
    constexpr std::string_view suffix = "}";
    budget.ConsumeSerializedBytes(prefix.size() + middle.size() + requestIdText.size() + suffix.size(), function);
    if (resultJson.size() > MaxCallSerializedBytes) {
        throw std::length_error(std::string(function) + ": per-call serialized output budget exceeded");
    }

    std::string response;
    response.reserve(prefix.size() + resultJson.size() + middle.size() + requestIdText.size() + suffix.size());
    response.append(prefix);
    response.append(resultJson);
    response.append(middle);
    response.append(requestIdText);
    response.append(suffix);

    ScopedStringRef responseImpl(CreateGuest8BitString(response));
    JsonString message{responseImpl.impl};
    for (std::size_t i = 0; i < channels.size(); ++i) {
        callbacks[i](channels[i], &message);
    }
}

struct DispatcherContext {
    BackendDispatcher* backendDispatcher;
    DOMStorageBackendDispatcherHandler* agent;
    DOMStorageBackendDispatcherHandlerVtable agentVtable;
};

DispatcherContext LoadDispatcherContext(DOMStorageBackendDispatcher* selfPtr, const char* function) {
    const DOMStorageBackendDispatcher self = ReadGuest(selfPtr, function, "DOMStorageBackendDispatcher");
    (void)ReadGuest(self.backendDispatcher, function, "BackendDispatcher");
    const DOMStorageBackendDispatcherHandler agent = ReadGuest(self.agent, function, "DOMStorageBackendDispatcherHandler");
    const DOMStorageBackendDispatcherHandlerVtable vtable = ReadGuest(agent.vtable, function, "DOMStorageBackendDispatcherHandler vtable");
    return {self.backendDispatcher, self.agent, vtable};
}

const JsonObject* LoadParametersPointer(JsonRefPtr<JsonObject>* parametersPtr, const char* function) {
    const JsonRefPtr<JsonObject> ref = ReadGuest(parametersPtr, function, "parameters RefPtr");
    if (ref.ptr) {
        (void)ReadGuest(ref.ptr, function, "parameters JSON::Object");
    }
    return ref.ptr;
}

bool HasNonEmptyError(const JsonString& error, const char* function) {
    if (!error.impl) return false;
    const StringImpl impl = ReadGuest(error.impl, function, "ErrorString");
    return impl.length != 0;
}

void FinalizeSimpleCommand(
    BackendDispatcher* backendPtr, std::int64_t requestId, ScopedStringRef& errorRef, CallBudget& budget, const char* function) {
    JsonString error{errorRef.impl};
    if (!HasNonEmptyError(error, function)) {
        budget.ConsumeSerializedBytes(2u, function);
        SendResponseJson(backendPtr, requestId, "{}", budget, function);
        return;
    }
    ReportProtocolErrorOwned(backendPtr, CommonErrorCode::ServerError, errorRef, budget, function);
}

} // namespace

extern "C" {

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>*) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    if (!context.agentVtable.enable) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::enable: null handler method");
    }
    JsonString error{nullptr};
    context.agentVtable.enable(context.agent, &error);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, budget, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>*) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    if (!context.agentVtable.disable) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::disable: null handler method");
    }
    JsonString error{nullptr};
    context.agentVtable.disable(context.agent, &error);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, budget, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", budget, __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.getDOMStorageItems' can't be processed", budget, __func__);
        return;
    }

    if (!context.agentVtable.getDOMStorageItems) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::getDOMStorageItems: null handler method");
    }

    JsonString error{nullptr};
    JsonRefPtr<JsonArray> outEntries{nullptr};
    context.agentVtable.getDOMStorageItems(context.agent, &error, inStorageId, &outEntries);
    ScopedStringRef errorRef(error.impl);
    ScopedJsonValueRef entriesGuard(outEntries.ptr ? &outEntries.ptr->base : nullptr);

    if (HasNonEmptyError(error, __func__)) {
        ReportProtocolErrorOwned(context.backendDispatcher, CommonErrorCode::ServerError, errorRef, budget, __func__);
        return;
    }

    if (!outEntries.ptr) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::getDOMStorageItems: handler returned null entries");
    }
    const JsonArray entries = ReadGuest(outEntries.ptr, __func__, "entries JSON::Array");
    if (entries.base.valueType != JsonValueType::Array) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::getDOMStorageItems: entries is not a JSON::Array");
    }

    std::string resultJson;
    AppendOutput(resultJson, "{\"entries\":", budget, __func__);
    SerializeJsonValue(resultJson, &outEntries.ptr->base, 0, budget, __func__);
    PushOutput(resultJson, '}', budget, __func__);
    SendResponseJson(context.backendDispatcher, requestId, resultJson, budget, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher17setDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", budget, __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    ScopedStringRef inKeyGuard(GetRequiredString(context.backendDispatcher, params, "key", budget, __func__));
    ScopedStringRef inValueGuard(GetRequiredString(context.backendDispatcher, params, "value", budget, __func__));

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.setDOMStorageItem' can't be processed", budget, __func__);
        return;
    }

    if (!context.agentVtable.setDOMStorageItem) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::setDOMStorageItem: null handler method");
    }

    JsonString error{nullptr};
    const JsonString inKey{inKeyGuard.impl};
    const JsonString inValue{inValueGuard.impl};
    context.agentVtable.setDOMStorageItem(context.agent, &error, inStorageId, &inKey, &inValue);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, budget, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20removeDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", budget, __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    ScopedStringRef inKeyGuard(GetRequiredString(context.backendDispatcher, params, "key", budget, __func__));

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.removeDOMStorageItem' can't be processed", budget, __func__);
        return;
    }

    if (!context.agentVtable.removeDOMStorageItem) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::removeDOMStorageItem: null handler method");
    }

    JsonString error{nullptr};
    const JsonString inKey{inKeyGuard.impl};
    context.agentVtable.removeDOMStorageItem(context.agent, &error, inStorageId, &inKey);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, budget, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    CallBudget budget;
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", budget, __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.clearDOMStorageItems' can't be processed", budget, __func__);
        return;
    }

    if (!context.agentVtable.clearDOMStorageItems) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::clearDOMStorageItems: null handler method");
    }

    JsonString error{nullptr};
    context.agentVtable.clearDOMStorageItems(context.agent, &error, inStorageId);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, budget, __func__);
}

}
