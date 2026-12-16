#ifndef CORE_LIBS_PRX_LIBSCEHTTP_SRC_OPTIONS_HPP
#define CORE_LIBS_PRX_LIBSCEHTTP_SRC_OPTIONS_HPP

#include "SceTypes.hpp"
#include "prx/libSceHttp/include/Http.hpp"
#include "prx/libSceHttp/src/AuthCache.hpp"
#include "prx/libSceHttp/src/Cookies.hpp"
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

enum class HttpObjectKind {
    Template,
    Connection,
    Request,
};

using HttpRequestHeaderStorage = std::vector<std::pair<std::string, std::string>>;

struct HttpRequestHeadersSnapshot {
    std::shared_ptr<const HttpRequestHeaderStorage> storage;
    std::vector<HttpRequestHeader> headers;
    std::uint32_t headerCount = 0;
    std::uint64_t contentLength = 0;
};

struct HttpOptions {
    HttpObjectKind kind = HttpObjectKind::Template;
    bool autoRedirect = true;
    bool authEnabled = false;
    int cookieEnabled = 0;
    bool nonblock = false;
    bool acceptEncodingGzip = false;
    bool delayBuildRequest = false;
    int epollId = -1;
    HttpEpollHandle epoll = nullptr;
    void* epollArgument = nullptr;
    int proxyHttpConf = 0;
    int proxyWlanConf = 0;
    std::uint16_t proxyPort = 0;
    std::string proxyHost;
    std::uint64_t contentLength = 0;
    std::deque<std::pair<std::string, std::string>> requestHeaders;
    std::shared_ptr<const HttpRequestHeaderStorage> exportedHeaders;
};

void AddHttpContext(int contextId);
void RemoveHttpContext(int contextId);
bool HttpInitialised();
bool IsHttpContext(int contextId);
void AddHttpTemplate(int templateId, int contextId, std::string userAgent);
void AddHttpConnection(int id, int parentId);
void AddHttpRequest(int id, int parentId, std::uint64_t contentLength);
void RemoveHttpObject(int id);
bool IsHttpConnection(int id);
bool IsHttpRequest(int id);
std::size_t CountHttpObjects(HttpObjectKind kind);
std::optional<HttpOptions> FindHttpOptions(int id);
std::optional<HttpObjectKind> FindHttpObjectKind(int id);
int AddHttpHeader(int id, std::string name, std::optional<std::string> value, bool overwrite);
int RemoveHttpHeader(int id, const std::string& name);
bool SetHttpOption(int id, bool HttpOptions::*option, bool enable);
bool SetHttpCookieEnabled(int id, int enable);
bool SetHttpProxy(int id, int httpConf, int wlanConf, std::string host, std::uint16_t port);
bool SetHttpEpollId(int id, int epollId);
bool SetHttpContextAcceptEncodingGzip(int contextId, bool enable);
bool SetHttpEpollBinding(int id, HttpEpollHandle epoll, void* argument);
bool AddHttpRequestHeaderEntry(int id, std::string name, std::string value, bool append);
bool RemoveHttpRequestHeaderEntry(int id, std::string_view name);
bool SetHttpRequestContentLengthValue(int id, std::uint64_t contentLength);
bool GetHttpRequestHeadersSnapshot(int requestId, bool includeHeaders, std::uint32_t headerCapacity, bool checkContentLength, std::size_t contentLengthCapacity, HttpRequestHeadersSnapshot& snapshot);

#endif
