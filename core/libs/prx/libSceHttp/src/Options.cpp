#include "prx/libSceHttp/include/Http.hpp"
#include "prx/libSceHttp/src/Options.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libSceHttp/src/GuestAccess.hpp"
#include "prx/libSceHttp/src/HttpErrors.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

namespace {

constexpr std::uint32_t SocketCreationCallbackSdkVersion = 0x01500000u;

constexpr std::uint32_t PrivateSslFlags = 0x2dffu;

std::mutex g_optionsMutex;
std::unordered_map<int, bool> g_contextAcceptEncodingGzip;
std::unordered_map<int, HttpOptions> g_objectOptions;

char asciiLower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool equalsIgnoreCase(std::string_view left, std::string_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (asciiLower(left[i]) != asciiLower(right[i])) return false;
    }
    return true;
}

bool EraseHttpHeaders(HttpOptions& options, std::string_view name) {
    return std::erase_if(options.requestHeaders, [&](const auto& entry) { return equalsIgnoreCase(entry.first, name); }) != 0;
}

}

void AddHttpContext(int contextId) {
    std::lock_guard lock(g_optionsMutex);
    g_contextAcceptEncodingGzip[contextId] = false;
}

void RemoveHttpContext(int contextId) {
    std::unique_lock lock(g_optionsMutex);
    g_contextAcceptEncodingGzip.erase(contextId);
    if (g_contextAcceptEncodingGzip.empty()) g_objectOptions.clear();
    lock.unlock();
    RemoveHttpCookieJar(contextId);
    RemoveHttpAuthCache(contextId);
}

bool HttpInitialised() {
    std::lock_guard lock(g_optionsMutex);
    return !g_contextAcceptEncodingGzip.empty();
}

bool IsHttpContext(int contextId) {
    std::lock_guard lock(g_optionsMutex);
    return g_contextAcceptEncodingGzip.contains(contextId);
}

void AddHttpTemplate(int templateId, int contextId, std::string userAgent) {
    std::lock_guard lock(g_optionsMutex);
    HttpOptions options;
    options.kind = HttpObjectKind::Template;
    if (const auto context = g_contextAcceptEncodingGzip.find(contextId); context != g_contextAcceptEncodingGzip.end()) options.acceptEncodingGzip = context->second;
    options.requestHeaders.emplace_back("User-Agent", std::move(userAgent));
    g_objectOptions[templateId] = std::move(options);
}

void AddHttpConnection(int id, int parentId) {
    std::lock_guard lock(g_optionsMutex);
    const auto parent = g_objectOptions.find(parentId);
    HttpOptions options = parent != g_objectOptions.end() ? parent->second : HttpOptions{};
    options.kind = HttpObjectKind::Connection;
    options.contentLength = 0;
    options.exportedHeaders.reset();
    g_objectOptions[id] = std::move(options);
}

void AddHttpRequest(int id, int parentId, std::uint64_t contentLength) {
    std::lock_guard lock(g_optionsMutex);
    const auto parent = g_objectOptions.find(parentId);
    HttpOptions options = parent != g_objectOptions.end() ? parent->second : HttpOptions{};
    options.kind = HttpObjectKind::Request;
    options.contentLength = contentLength;
    options.exportedHeaders.reset();
    g_objectOptions[id] = std::move(options);
}

void RemoveHttpObject(int id) {
    std::lock_guard lock(g_optionsMutex);
    g_objectOptions.erase(id);
}

bool IsHttpConnection(int id) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    return found != g_objectOptions.end() && found->second.kind == HttpObjectKind::Connection;
}

bool IsHttpRequest(int id) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    return found != g_objectOptions.end() && found->second.kind == HttpObjectKind::Request;
}

std::size_t CountHttpObjects(HttpObjectKind kind) {
    std::lock_guard lock(g_optionsMutex);
    std::size_t count = 0;
    for (const auto& entry : g_objectOptions) {
        if (entry.second.kind == kind) ++count;
    }
    return count;
}

std::optional<HttpOptions> FindHttpOptions(int id) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return std::nullopt;
    return found->second;
}

std::optional<HttpObjectKind> FindHttpObjectKind(int id) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return std::nullopt;
    return found->second.kind;
}

int AddHttpHeader(int id, std::string name, std::optional<std::string> value, bool overwrite) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return ERROR_INVALID_ID;
    if (overwrite) EraseHttpHeaders(found->second, name);
    if (!value) return ERROR_INVALID_VALUE;
    found->second.requestHeaders.emplace_back(std::move(name), std::move(*value));
    return 0;
}

int RemoveHttpHeader(int id, const std::string& name) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return ERROR_INVALID_ID;
    return EraseHttpHeaders(found->second, name) ? 0 : ERROR_HTTP_NOT_FOUND;
}

bool SetHttpOption(int id, bool HttpOptions::*option, bool enable) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.*option = enable;
    return true;
}

bool SetHttpCookieEnabled(int id, int enable) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.cookieEnabled = enable;
    return true;
}

bool SetHttpProxy(int id, int httpConf, int wlanConf, std::string host, std::uint16_t port) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.proxyHttpConf = httpConf;
    found->second.proxyWlanConf = wlanConf;
    found->second.proxyHost = std::move(host);
    found->second.proxyPort = port;
    return true;
}

bool SetHttpEpollId(int id, int epollId) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.epollId = epollId;
    return true;
}

bool SetHttpContextAcceptEncodingGzip(int contextId, bool enable) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_contextAcceptEncodingGzip.find(contextId);
    if (found == g_contextAcceptEncodingGzip.end()) return false;
    found->second = enable;
    return true;
}

bool SetHttpEpollBinding(int id, HttpEpollHandle epoll, void* argument) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.epoll = epoll;
    found->second.epollArgument = argument;
    return true;
}

bool AddHttpRequestHeaderEntry(int id, std::string name, std::string value, bool append) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    auto& headers = found->second.requestHeaders;
    if (!append) {
        std::erase_if(headers, [&](const auto& entry) { return equalsIgnoreCase(entry.first, name); });
    }
    headers.emplace_back(std::move(name), std::move(value));
    return true;
}

bool RemoveHttpRequestHeaderEntry(int id, std::string_view name) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    std::erase_if(found->second.requestHeaders, [&](const auto& entry) { return equalsIgnoreCase(entry.first, name); });
    return true;
}

bool SetHttpRequestContentLengthValue(int id, std::uint64_t contentLength) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(id);
    if (found == g_objectOptions.end()) return false;
    found->second.contentLength = contentLength;
    return true;
}

bool GetHttpRequestHeadersSnapshot(int requestId, bool includeHeaders, std::uint32_t headerCapacity, bool checkContentLength, std::size_t contentLengthCapacity, HttpRequestHeadersSnapshot& snapshot) {
    std::lock_guard lock(g_optionsMutex);
    const auto found = g_objectOptions.find(requestId);
    if (found == g_objectOptions.end() || found->second.kind != HttpObjectKind::Request) return false;
    snapshot.storage.reset();
    snapshot.headers.clear();
    snapshot.headerCount = static_cast<std::uint32_t>(found->second.requestHeaders.size());
    snapshot.contentLength = found->second.contentLength;
    if (!includeHeaders || headerCapacity < snapshot.headerCount || snapshot.headerCount == 0) return true;
    if (checkContentLength && contentLengthCapacity < std::to_string(snapshot.contentLength).size() + 1) return true;
    auto storage = std::make_shared<HttpRequestHeaderStorage>(found->second.requestHeaders.begin(), found->second.requestHeaders.end());
    snapshot.headers.reserve(storage->size());
    for (const auto& entry : *storage) {
        snapshot.headers.push_back(HttpRequestHeader{entry.first.c_str(), entry.second.c_str()});
    }
    found->second.exportedHeaders = storage;
    snapshot.storage = std::move(storage);
    return true;
}

extern "C" {

int APS5_VABI sceHttpGetAutoRedirect(int id, int* enable) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!enable) return ERROR_INVALID_VALUE;
    const auto options = FindHttpOptions(id);
    if (!options) return ERROR_INVALID_ID;
    if (!HttpGuest::Store(enable, options->autoRedirect ? 1 : 0)) return ERROR_INVALID_VALUE;
    return 0;
}

int APS5_VABI sceHttpGetNonblock(int id, int* enable) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!enable) return ERROR_INVALID_VALUE;
    const auto options = FindHttpOptions(id);
    if (!options) return ERROR_INVALID_ID;
    if (!HttpGuest::Store(enable, options->nonblock ? 1 : 0)) return ERROR_INVALID_VALUE;
    return 0;
}

int APS5_VABI sceHttpTryGetNonblock(int id, int* enable) {
    return sceHttpGetNonblock(id, enable);
}

int APS5_VABI sceHttpGetAcceptEncodingGZIPEnabled(int id, int* enable) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!enable) return ERROR_INVALID_VALUE;
    const auto options = FindHttpOptions(id);
    if (!options) return ERROR_INVALID_ID;
    if (!HttpGuest::Store(enable, options->acceptEncodingGzip ? 1 : 0)) return ERROR_INVALID_VALUE;
    return 0;
}

int APS5_VABI sceHttpSetAcceptEncodingGZIPEnabled(int id, int enable) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    return SetHttpOption(id, &HttpOptions::acceptEncodingGzip, enable != 0) ? 0 : ERROR_INVALID_ID;
}

int APS5_VABI sceHttpGetEpoll(int id, HttpEpollHandle* epoll, void** argument) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if (!epoll) return ERROR_INVALID_VALUE;
    const auto options = FindHttpOptions(id);
    if (!options) return ERROR_INVALID_ID;
    if (!HttpGuest::Store(epoll, options->epoll)) return ERROR_INVALID_VALUE;
    if (argument && !HttpGuest::Store(argument, options->epollArgument)) return ERROR_INVALID_VALUE;
    return 0;
}

int APS5_VABI sceHttpCacheRedirectedConnectionEnabled(int id, int enable) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    (void)enable;
    return FindHttpOptions(id) ? 0 : ERROR_INVALID_ID;
}

int APS5_VABI sceHttpsEnableOptionPrivate(int id, std::uint32_t sslFlags) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    if ((sslFlags & ~PrivateSslFlags) != 0) return ERROR_INVALID_VALUE;
    return FindHttpOptions(id) ? 0 : ERROR_INVALID_ID;
}

int APS5_VABI sceHttpsDisableOptionPrivate(int id, std::uint32_t sslFlags) {
    return sceHttpsEnableOptionPrivate(id, sslFlags);
}

int APS5_VABI sceHttpSetSocketCreationCallback(std::int32_t id, HttpSocketCreationCallback callback, void* userArg) {
    if (!HttpInitialised()) return ERROR_BEFORE_INIT;
    (void)callback;
    (void)userArg;
    if (!FindHttpOptions(id)) return ERROR_INVALID_ID;
    return ApplicationCompiledSdkVersion() < SocketCreationCallbackSdkVersion ? ERROR_INVALID_VALUE : 0;
}

}
