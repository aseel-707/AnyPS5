#include "prx/libSceHttp/src/AuthCache.hpp"
#include "prx/libSceHttp/src/GuestAccess.hpp"
#include "prx/libSceHttp/src/HttpErrors.hpp"
#include "prx/libSceHttp/src/Options.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr std::array<std::uint8_t, 8> AuthCacheMagic{'A', 'P', 'S', '5', 'A', 'C', '1', 0};
constexpr std::size_t MaxAuthCacheEntries = 1024;
constexpr std::size_t MaxAuthCacheBlobSize = 4u * 1024u * 1024u;
constexpr std::size_t MinAuthEntryBytes = 4 + 2 + 4 * 4;

struct AuthCacheEntry {
    std::uint32_t authType = 0;
    std::uint16_t port = 0;
    std::string host;
    std::string realm;
    std::string username;
    std::string password;
};

struct AuthCacheStore {
    std::vector<AuthCacheEntry> entries;
};

std::mutex g_authCacheMutex;
std::unordered_map<int, AuthCacheStore> g_authCaches;

void appendU16(std::vector<std::uint8_t>& output, std::uint16_t value) {
    output.push_back(static_cast<std::uint8_t>(value & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void appendU32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) output.push_back(static_cast<std::uint8_t>(value >> shift));
}

void appendString(std::vector<std::uint8_t>& output, const std::string& text) {
    appendU32(output, static_cast<std::uint32_t>(text.size()));
    output.insert(output.end(), text.begin(), text.end());
}

bool take(std::vector<std::uint8_t>::const_iterator& cursor, std::vector<std::uint8_t>::const_iterator end, void* destination, std::size_t bytes) {
    if (static_cast<std::size_t>(end - cursor) < bytes) return false;
    std::memcpy(destination, &*cursor, bytes);
    cursor += bytes;
    return true;
}

bool takeU16(std::vector<std::uint8_t>::const_iterator& cursor, std::vector<std::uint8_t>::const_iterator end, std::uint16_t& value) {
    std::uint8_t bytes[2]{};
    if (!take(cursor, end, bytes, 2)) return false;
    value = static_cast<std::uint16_t>(bytes[0] | (static_cast<std::uint16_t>(bytes[1]) << 8));
    return true;
}

bool takeU32(std::vector<std::uint8_t>::const_iterator& cursor, std::vector<std::uint8_t>::const_iterator end, std::uint32_t& value) {
    value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        std::uint8_t byte = 0;
        if (!take(cursor, end, &byte, 1)) return false;
        value |= static_cast<std::uint32_t>(byte) << shift;
    }
    return true;
}

bool takeString(std::vector<std::uint8_t>::const_iterator& cursor, std::vector<std::uint8_t>::const_iterator end, std::string& text) {
    std::uint32_t length = 0;
    if (!takeU32(cursor, end, length)) return false;
    if (static_cast<std::size_t>(end - cursor) < length) return false;
    if (length == 0) {
        text.clear();
        return true;
    }
    text.assign(reinterpret_cast<const char*>(&*cursor), length);
    cursor += length;
    return true;
}

std::vector<std::uint8_t> serializeCache(const AuthCacheStore& store) {
    std::vector<std::uint8_t> output(AuthCacheMagic.begin(), AuthCacheMagic.end());
    appendU32(output, static_cast<std::uint32_t>(store.entries.size()));
    for (const AuthCacheEntry& entry : store.entries) {
        appendU32(output, entry.authType);
        appendU16(output, entry.port);
        appendString(output, entry.host);
        appendString(output, entry.realm);
        appendString(output, entry.username);
        appendString(output, entry.password);
    }
    return output;
}

bool deserializeCache(const std::vector<std::uint8_t>& input, std::vector<AuthCacheEntry>& entries) {
    auto cursor = input.begin();
    const auto end = input.end();
    if (static_cast<std::size_t>(end - cursor) < AuthCacheMagic.size()) return false;
    if (!std::equal(AuthCacheMagic.begin(), AuthCacheMagic.end(), cursor)) return false;
    cursor += AuthCacheMagic.size();
    std::uint32_t count = 0;
    if (!takeU32(cursor, end, count)) return false;
    if (count > MaxAuthCacheEntries || count > static_cast<std::size_t>(end - cursor) / MinAuthEntryBytes) return false;
    entries.clear();
    entries.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        AuthCacheEntry entry;
        if (!takeU32(cursor, end, entry.authType) || !takeU16(cursor, end, entry.port) ||
            !takeString(cursor, end, entry.host) || !takeString(cursor, end, entry.realm) ||
            !takeString(cursor, end, entry.username) || !takeString(cursor, end, entry.password)) {
            return false;
        }
        if (entry.host.empty()) return false;
        entries.push_back(std::move(entry));
    }
    return cursor == end;
}

}

void ClearHttpAuthCache(int contextId) {
    std::lock_guard lock(g_authCacheMutex);
    if (const auto found = g_authCaches.find(contextId); found != g_authCaches.end()) found->second.entries.clear();
}

void RemoveHttpAuthCache(int contextId) {
    std::lock_guard lock(g_authCacheMutex);
    g_authCaches.erase(contextId);
}

int ExportHttpAuthCache(int contextId, void* buffer, std::size_t size, std::size_t* requiredSize) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!IsHttpContext(contextId)) return ERROR_INVALID_ID;
    if (!requiredSize) return ERROR_INVALID_VALUE;
    std::vector<std::uint8_t> blob;
    {
        std::lock_guard lock(g_authCacheMutex);
        if (!IsHttpContext(contextId)) return ERROR_INVALID_ID;
        try {
            const auto found = g_authCaches.find(contextId);
            blob = found != g_authCaches.end() ? serializeCache(found->second) : serializeCache(AuthCacheStore{});
        } catch (const std::bad_alloc&) {
            return ERROR_OUT_OF_MEMORY;
        }
    }
    const std::size_t required = blob.size();
    if (!HttpGuest::Store(requiredSize, required)) return ERROR_INVALID_VALUE;
    if (!buffer) return 0;
    if (size < required) return ERROR_OUT_OF_SIZE;
    return HttpGuest::CopyOut(buffer, blob.data(), required) ? 0 : ERROR_INVALID_VALUE;
}

int ImportHttpAuthCache(int contextId, const void* buffer, std::size_t size) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!IsHttpContext(contextId)) return ERROR_INVALID_ID;
    if (!buffer || size < AuthCacheMagic.size()) return ERROR_INVALID_VALUE;
    if (size > MaxAuthCacheBlobSize) return ERROR_OUT_OF_SIZE;
    std::vector<std::uint8_t> input;
    std::vector<AuthCacheEntry> entries;
    try {
        input.resize(size);
    } catch (const std::bad_alloc&) {
        return ERROR_OUT_OF_MEMORY;
    }
    if (!HttpGuest::CopyIn(input.data(), buffer, size)) return ERROR_INVALID_VALUE;
    try {
        if (!deserializeCache(input, entries)) return ERROR_INVALID_VALUE;
    } catch (const std::bad_alloc&) {
        return ERROR_OUT_OF_MEMORY;
    }
    std::lock_guard lock(g_authCacheMutex);
    if (!IsHttpContext(contextId)) return ERROR_INVALID_ID;
    try {
        g_authCaches[contextId].entries = std::move(entries);
    } catch (const std::bad_alloc&) {
        return ERROR_OUT_OF_MEMORY;
    }
    return 0;
}
