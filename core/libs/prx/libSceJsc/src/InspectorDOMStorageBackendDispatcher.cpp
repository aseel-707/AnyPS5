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

bool StringImplEqualsAscii(const StringImpl* implPtr, std::string_view expected, const char* function) {
    if (!implPtr) return false;
    const StringImpl impl = ReadGuest(implPtr, function, "StringImpl");
    if (impl.length != expected.size()) return false;
    if (impl.length == 0) return true;
    if (!impl.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
    if (impl.hashAndFlags & StringImplFlag8Bit) {
        std::string buffer(impl.length, '\0');
        if (!GuestBytes(impl.data).CopyIn(buffer.data(), impl.length)) {
            throw std::invalid_argument(std::string(function) + ": unreadable 8-bit StringImpl characters");
        }
        return std::memcmp(buffer.data(), expected.data(), impl.length) == 0;
    }
    std::vector<char16_t> buffer(impl.length);
    if (!GuestPtr<char16_t>(impl.data).CopyIn(buffer.data(), impl.length)) {
        throw std::invalid_argument(std::string(function) + ": unreadable 16-bit StringImpl characters");
    }
    for (unsigned i = 0; i < impl.length; ++i) {
        if (buffer[i] != static_cast<unsigned char>(expected[i])) return false;
    }
    return true;
}

bool StringImplEquals(const StringImpl* aPtr, const StringImpl* bPtr, const char* function) {
    if (aPtr == bPtr) return true;
    if (!aPtr || !bPtr) return false;
    const StringImpl a = ReadGuest(aPtr, function, "StringImpl");
    const StringImpl b = ReadGuest(bPtr, function, "StringImpl");
    if (a.length != b.length) return false;
    if (a.length == 0) return true;
    if (!a.data || !b.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
    const bool a8 = (a.hashAndFlags & StringImplFlag8Bit) != 0;
    const bool b8 = (b.hashAndFlags & StringImplFlag8Bit) != 0;
    if (a8 && b8) {
        std::vector<std::uint8_t> bufA(a.length);
        std::vector<std::uint8_t> bufB(b.length);
        if (!GuestBytes(a.data).CopyIn(bufA.data(), a.length) || !GuestBytes(b.data).CopyIn(bufB.data(), b.length)) {
            throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
        }
        return std::memcmp(bufA.data(), bufB.data(), a.length) == 0;
    }
    std::vector<char16_t> bufA(a.length);
    std::vector<char16_t> bufB(b.length);
    if (a8) {
        std::vector<std::uint8_t> tmp(a.length);
        if (!GuestBytes(a.data).CopyIn(tmp.data(), a.length)) throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
        for (unsigned i = 0; i < a.length; ++i) bufA[i] = tmp[i];
    } else if (!GuestPtr<char16_t>(a.data).CopyIn(bufA.data(), a.length)) {
        throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
    }
    if (b8) {
        std::vector<std::uint8_t> tmp(b.length);
        if (!GuestBytes(b.data).CopyIn(tmp.data(), b.length)) throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
        for (unsigned i = 0; i < b.length; ++i) bufB[i] = tmp[i];
    } else if (!GuestPtr<char16_t>(b.data).CopyIn(bufB.data(), b.length)) {
        throw std::invalid_argument(std::string(function) + ": unreadable StringImpl data");
    }
    return bufA == bufB;
}

StringImpl* DeletedKeySentinel() {
    return reinterpret_cast<StringImpl*>(~std::uintptr_t(0));
}

bool FindObjectProperty(const JsonObject* objectPtr, std::string_view name, JsonValue*& outValue, const char* function) {
    outValue = nullptr;
    if (!objectPtr) return false;
    const JsonObject object = ReadGuest(objectPtr, function, "JSON::Object");
    if (!object.mapTable) return false;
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
    std::vector<JsonKeyValuePair> buckets(tableSize);
    if (!GuestPtr<JsonKeyValuePair>(object.mapTable).CopyIn(buckets.data(), tableSize)) {
        throw std::invalid_argument(std::string(function) + ": unreadable JSON::Object map buckets");
    }
    for (unsigned i = 0; i < tableSize; ++i) {
        StringImpl* key = buckets[i].key.impl;
        if (!key || key == DeletedKeySentinel()) continue;
        if (StringImplEqualsAscii(key, name, function)) {
            outValue = buckets[i].value;
            return true;
        }
    }
    return false;
}

bool FindObjectPropertyByString(const JsonObject& object, const StringImpl* keyPtr, JsonValue*& outValue, const char* function) {
    outValue = nullptr;
    if (!object.mapTable || !keyPtr) return false;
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
    std::vector<JsonKeyValuePair> buckets(tableSize);
    if (!GuestPtr<JsonKeyValuePair>(object.mapTable).CopyIn(buckets.data(), tableSize)) {
        throw std::invalid_argument(std::string(function) + ": unreadable JSON::Object map buckets");
    }
    for (unsigned i = 0; i < tableSize; ++i) {
        StringImpl* bucketKey = buckets[i].key.impl;
        if (!bucketKey || bucketKey == DeletedKeySentinel()) continue;
        if (StringImplEquals(bucketKey, keyPtr, function)) {
            outValue = buckets[i].value;
            return true;
        }
    }
    return false;
}

bool HasProtocolErrors(const BackendDispatcher* backendPtr, const char* function) {
    const BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    return backend.protocolErrors.size > 0;
}

void ReportProtocolErrorOwned(BackendDispatcher* backendPtr, CommonErrorCode errorCode, ScopedStringRef& ownedMessage, const char* function) {
    BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    auto& errors = backend.protocolErrors;
    if (errors.size > errors.capacity || (errors.size && !errors.buffer)) {
        throw std::invalid_argument(std::string(function) + ": corrupt BackendDispatcher protocolErrors vector");
    }
    if (errors.size == errors.capacity) {
        const std::size_t grown = static_cast<std::size_t>(errors.capacity) + static_cast<std::size_t>(errors.capacity) / 4u + 1u;
        const std::size_t minimum = std::max<std::size_t>(grown, VectorMinCapacity);
        const std::size_t needed = static_cast<std::size_t>(errors.size) + 1u;
        const std::size_t newCapacity = std::max(minimum, needed);
        if (newCapacity > ProtocolErrorMaxCapacity) {
            throw std::length_error(std::string(function) + ": BackendDispatcher protocolErrors overflow");
        }
        auto* newBuffer = static_cast<ProtocolErrorEntry*>(AllocateGuest(newCapacity * sizeof(ProtocolErrorEntry)));
        if (errors.size > 0) {
            std::vector<ProtocolErrorEntry> existing(errors.size);
            if (!GuestPtr<ProtocolErrorEntry>(errors.buffer).CopyIn(existing.data(), errors.size) ||
                !GuestPtr<ProtocolErrorEntry>(newBuffer).CopyOut(existing.data(), errors.size)) {
                FreeGuest(newBuffer);
                throw std::invalid_argument(std::string(function) + ": failed to grow BackendDispatcher protocolErrors");
            }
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

void ReportProtocolErrorText(BackendDispatcher* backendPtr, CommonErrorCode errorCode, std::string_view message, const char* function) {
    ScopedStringRef owned(CreateGuest8BitString(message));
    ReportProtocolErrorOwned(backendPtr, errorCode, owned, function);
}

JsonObject* GetRequiredObject(BackendDispatcher* backendPtr, const JsonObject* params, std::string_view name, const char* function) {
    if (!params) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "'params' object must contain required parameter '" + std::string(name) + "' with type 'Object'.", function);
        return nullptr;
    }
    JsonValue* valuePtr = nullptr;
    if (!FindObjectProperty(params, name, valuePtr, function)) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' with type 'Object' was not found.", function);
        return nullptr;
    }
    if (!valuePtr) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'Object'.", function);
        return nullptr;
    }
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    if (value.valueType != JsonValueType::Object) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'Object'.", function);
        return nullptr;
    }
    auto* objectPtr = reinterpret_cast<JsonObject*>(valuePtr);
    (void)ReadGuest(objectPtr, function, "JSON::Object");
    return objectPtr;
}

StringImpl* GetRequiredString(BackendDispatcher* backendPtr, const JsonObject* params, std::string_view name, const char* function) {
    if (!params) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "'params' object must contain required parameter '" + std::string(name) + "' with type 'String'.", function);
        return nullptr;
    }
    JsonValue* valuePtr = nullptr;
    if (!FindObjectProperty(params, name, valuePtr, function)) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' with type 'String' was not found.", function);
        return nullptr;
    }
    if (!valuePtr) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'String'.", function);
        return nullptr;
    }
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    if (value.valueType != JsonValueType::String) {
        ReportProtocolErrorText(backendPtr, CommonErrorCode::InvalidParams,
            "Parameter '" + std::string(name) + "' has wrong type. It must be 'String'.", function);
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

void AppendEscapedStringImpl(std::string& output, const StringImpl* implPtr, const char* function) {
    output.push_back('"');
    if (implPtr) {
        const StringImpl impl = ReadGuest(implPtr, function, "StringImpl");
        if (impl.length > 0) {
            if (!impl.data) throw std::invalid_argument(std::string(function) + ": null StringImpl data");
            const bool is8Bit = (impl.hashAndFlags & StringImplFlag8Bit) != 0;
            std::vector<char16_t> codeUnits(impl.length);
            if (is8Bit) {
                std::vector<std::uint8_t> bytes(impl.length);
                if (!GuestBytes(impl.data).CopyIn(bytes.data(), impl.length)) {
                    throw std::invalid_argument(std::string(function) + ": unreadable 8-bit StringImpl data");
                }
                for (unsigned i = 0; i < impl.length; ++i) codeUnits[i] = bytes[i];
            } else {
                if (!GuestPtr<char16_t>(impl.data).CopyIn(codeUnits.data(), impl.length)) {
                    throw std::invalid_argument(std::string(function) + ": unreadable 16-bit StringImpl data");
                }
            }
            for (char16_t codeUnit : codeUnits) {
                switch (codeUnit) {
                case '\b':
                    output.append("\\b");
                    continue;
                case '\f':
                    output.append("\\f");
                    continue;
                case '\n':
                    output.append("\\n");
                    continue;
                case '\r':
                    output.append("\\r");
                    continue;
                case '\t':
                    output.append("\\t");
                    continue;
                case '\\':
                    output.append("\\\\");
                    continue;
                case '"':
                    output.append("\\\"");
                    continue;
                }
                if (codeUnit >= 32 && codeUnit < 127 && codeUnit != '<' && codeUnit != '>') {
                    output.push_back(static_cast<char>(codeUnit));
                    continue;
                }
                const char escaped[] = {'\\', 'u', HexDigit(codeUnit >> 12), HexDigit(codeUnit >> 8), HexDigit(codeUnit >> 4), HexDigit(codeUnit)};
                output.append(escaped, sizeof(escaped));
            }
        }
    }
    output.push_back('"');
}

void AppendJsonNumber(std::string& output, double number) {
    if (!std::isfinite(number)) {
        output.append("null");
        return;
    }
    if (number == 0.0) {
        output.push_back('0');
        return;
    }
    const double truncated = std::trunc(number);
    if (truncated == number && number >= -9007199254740992.0 && number <= 9007199254740992.0) {
        output.append(std::to_string(static_cast<std::int64_t>(truncated)));
        return;
    }
    char buffer[64]{};
    const int written = std::snprintf(buffer, sizeof(buffer), "%.17g", number);
    if (written <= 0) {
        output.append("null");
        return;
    }
    output.append(buffer, static_cast<std::size_t>(written));
}

void SerializeJsonValue(std::string& output, const JsonValue* valuePtr, int depth, const char* function) {
    if (depth > JsonMaxDepth) {
        throw std::invalid_argument(std::string(function) + ": JSON nesting depth exceeded");
    }
    const JsonValue value = ReadGuest(valuePtr, function, "JSON::Value");
    switch (value.valueType) {
    case JsonValueType::Null:
        output.append("null");
        return;
    case JsonValueType::Boolean:
        output.append(value.data.boolean ? "true" : "false");
        return;
    case JsonValueType::Double:
    case JsonValueType::Integer:
        AppendJsonNumber(output, value.data.number);
        return;
    case JsonValueType::String:
        AppendEscapedStringImpl(output, value.data.string, function);
        return;
    case JsonValueType::Array: {
        const JsonArray array = ReadGuest(reinterpret_cast<const JsonArray*>(valuePtr), function, "JSON::Array");
        if (array.elementsSize > array.elementsCapacity || (array.elementsSize && !array.elementsBuffer)) {
            throw std::invalid_argument(std::string(function) + ": invalid JSON::Array storage");
        }
        output.push_back('[');
        if (array.elementsSize > 0) {
            std::vector<JsonValue*> elements(array.elementsSize);
            if (!GuestPtr<JsonValue*>(array.elementsBuffer).CopyIn(elements.data(), array.elementsSize)) {
                throw std::invalid_argument(std::string(function) + ": unreadable JSON::Array elements");
            }
            for (unsigned i = 0; i < array.elementsSize; ++i) {
                if (i) output.push_back(',');
                SerializeJsonValue(output, elements[i], depth + 1, function);
            }
        }
        output.push_back(']');
        return;
    }
    case JsonValueType::Object: {
        const JsonObject object = ReadGuest(reinterpret_cast<const JsonObject*>(valuePtr), function, "JSON::Object");
        if (object.orderSize > object.orderCapacity || (object.orderSize && !object.orderBuffer)) {
            throw std::invalid_argument(std::string(function) + ": invalid JSON::Object order storage");
        }
        output.push_back('{');
        if (object.orderSize > 0) {
            std::vector<JsonString> keys(object.orderSize);
            if (!GuestPtr<JsonString>(object.orderBuffer).CopyIn(keys.data(), object.orderSize)) {
                throw std::invalid_argument(std::string(function) + ": unreadable JSON::Object order keys");
            }
            for (unsigned i = 0; i < object.orderSize; ++i) {
                if (i) output.push_back(',');
                AppendEscapedStringImpl(output, keys[i].impl, function);
                output.push_back(':');
                JsonValue* propValue = nullptr;
                if (!FindObjectPropertyByString(object, keys[i].impl, propValue, function)) {
                    throw std::invalid_argument(std::string(function) + ": missing JSON::Object property for order key");
                }
                SerializeJsonValue(output, propValue, depth + 1, function);
            }
        }
        output.push_back('}');
        return;
    }
    }
    throw std::invalid_argument(std::string(function) + ": unknown JSON::Value type");
}

void SendResponseJson(BackendDispatcher* backendPtr, std::int64_t requestId, std::string_view resultJson, const char* function) {
    const BackendDispatcher backend = ReadGuest(backendPtr, function, "BackendDispatcher");
    const FrontendRouter router = ReadGuest(backend.frontendRouter, function, "FrontendRouter");
    if (router.size > router.capacity || (router.size && !router.buffer)) {
        throw std::invalid_argument(std::string(function) + ": invalid FrontendRouter connections");
    }
    std::vector<FrontendChannel*> channels(router.size);
    if (router.size > 0 && !GuestPtr<FrontendChannel*>(router.buffer).CopyIn(channels.data(), router.size)) {
        throw std::invalid_argument(std::string(function) + ": unreadable FrontendRouter channel buffer");
    }
    std::vector<void (APS5_VABI*)(FrontendChannel*, const JsonString*)> callbacks;
    callbacks.reserve(router.size);
    for (FrontendChannel* channelPtr : channels) {
        const FrontendChannel channel = ReadGuest(channelPtr, function, "FrontendChannel");
        const FrontendChannelVtable vtable = ReadGuest(channel.vtable, function, "FrontendChannel vtable");
        if (!vtable.sendMessageToFrontend) {
            throw std::invalid_argument(std::string(function) + ": null FrontendChannel::sendMessageToFrontend");
        }
        callbacks.push_back(vtable.sendMessageToFrontend);
    }

    std::string response;
    response.reserve(resultJson.size() + 32u);
    response.append("{\"result\":");
    response.append(resultJson);
    response.append(",\"id\":");
    response.append(std::to_string(requestId));
    response.push_back('}');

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

void FinalizeSimpleCommand(BackendDispatcher* backendPtr, std::int64_t requestId, ScopedStringRef& errorRef, const char* function) {
    JsonString error{errorRef.impl};
    if (!HasNonEmptyError(error, function)) {
        SendResponseJson(backendPtr, requestId, "{}", function);
        return;
    }
    ReportProtocolErrorOwned(backendPtr, CommonErrorCode::ServerError, errorRef, function);
}

} // namespace

extern "C" {

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher6enableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>*) {
    const auto context = LoadDispatcherContext(self, __func__);
    if (!context.agentVtable.enable) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::enable: null handler method");
    }
    JsonString error{nullptr};
    context.agentVtable.enable(context.agent, &error);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher7disableElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>*) {
    const auto context = LoadDispatcherContext(self, __func__);
    if (!context.agentVtable.disable) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::disable: null handler method");
    }
    JsonString error{nullptr};
    context.agentVtable.disable(context.agent, &error);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher18getDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.getDOMStorageItems' can't be processed", __func__);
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
        ReportProtocolErrorOwned(context.backendDispatcher, CommonErrorCode::ServerError, errorRef, __func__);
        return;
    }

    if (!outEntries.ptr) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::getDOMStorageItems: handler returned null entries");
    }
    const JsonArray entries = ReadGuest(outEntries.ptr, __func__, "entries JSON::Array");
    if (entries.base.valueType != JsonValueType::Array) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::getDOMStorageItems: entries is not a JSON::Array");
    }

    std::string resultJson = "{\"entries\":";
    SerializeJsonValue(resultJson, &outEntries.ptr->base, 0, __func__);
    resultJson.push_back('}');
    SendResponseJson(context.backendDispatcher, requestId, resultJson, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher17setDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    ScopedStringRef inKeyGuard(GetRequiredString(context.backendDispatcher, params, "key", __func__));
    ScopedStringRef inValueGuard(GetRequiredString(context.backendDispatcher, params, "value", __func__));

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.setDOMStorageItem' can't be processed", __func__);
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
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20removeDOMStorageItemElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    ScopedStringRef inKeyGuard(GetRequiredString(context.backendDispatcher, params, "key", __func__));

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.removeDOMStorageItem' can't be processed", __func__);
        return;
    }

    if (!context.agentVtable.removeDOMStorageItem) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::removeDOMStorageItem: null handler method");
    }

    JsonString error{nullptr};
    const JsonString inKey{inKeyGuard.impl};
    context.agentVtable.removeDOMStorageItem(context.agent, &error, inStorageId, &inKey);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, __func__);
}

void APS5_VABI _ZN9Inspector27DOMStorageBackendDispatcher20clearDOMStorageItemsElON3WTF6RefPtrINS1_8JSONImpl6ObjectENS1_13DumbPtrTraitsIS4_EEEE(
    DOMStorageBackendDispatcher* self, std::int64_t requestId, JsonRefPtr<JsonObject>* parameters) {
    const auto context = LoadDispatcherContext(self, __func__);
    const JsonObject* params = LoadParametersPointer(parameters, __func__);

    JsonObject* inStorageId = GetRequiredObject(context.backendDispatcher, params, "storageId", __func__);
    if (inStorageId) RefJsonValue(&inStorageId->base, __func__);
    ScopedJsonValueRef storageIdGuard(inStorageId ? &inStorageId->base : nullptr);

    if (HasProtocolErrors(context.backendDispatcher, __func__)) {
        ReportProtocolErrorText(context.backendDispatcher, CommonErrorCode::InvalidParams,
            "Some arguments of method 'DOMStorage.clearDOMStorageItems' can't be processed", __func__);
        return;
    }

    if (!context.agentVtable.clearDOMStorageItems) {
        throw std::invalid_argument("Inspector::DOMStorageBackendDispatcher::clearDOMStorageItems: null handler method");
    }

    JsonString error{nullptr};
    context.agentVtable.clearDOMStorageItems(context.agent, &error, inStorageId);
    ScopedStringRef errorRef(error.impl);
    FinalizeSimpleCommand(context.backendDispatcher, requestId, errorRef, __func__);
}

}
