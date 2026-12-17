#include "prx/libSceHttp/include/Http.hpp"
#include "SceTypes.hpp"
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {

constexpr int BeforeInit = static_cast<int>(0x80431001u);
constexpr int InvalidId = static_cast<int>(0x80431100u);
constexpr int OutOfSize = static_cast<int>(0x80431104u);
constexpr int InvalidValue = static_cast<int>(0x804311FEu);
constexpr int UnknownId = 0x7fff0000;
constexpr int SavedErrno = 71;

void Check(bool value, int line, const char* what) {
    if (value) return;
    std::fprintf(stderr, "GuestHttpExports failed at line %d: %s\n", line, what);
    std::abort();
}

#define Require(value, what) Check((value), __LINE__, (what))

#define RequireErrno(call, expected, what) \
    do { \
        errno = SavedErrno; \
        Require((call) == (expected), (what)); \
        Require(errno == SavedErrno, "errno was not preserved"); \
    } while (0)

void AppendU16(std::vector<std::uint8_t>& blob, std::uint16_t value) {
    blob.push_back(static_cast<std::uint8_t>(value & 0xffu));
    blob.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffu));
}

void AppendU32(std::vector<std::uint8_t>& blob, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) blob.push_back(static_cast<std::uint8_t>(value >> shift));
}

void AppendString(std::vector<std::uint8_t>& blob, const char* text) {
    const std::size_t length = std::strlen(text);
    AppendU32(blob, static_cast<std::uint32_t>(length));
    blob.insert(blob.end(), text, text + length);
}

std::vector<std::uint8_t> BuildAuthBlob(const char* host, std::uint16_t port, const char* realm, const char* user, const char* pass) {
    std::vector<std::uint8_t> blob{'A', 'P', 'S', '5', 'A', 'C', '1', 0};
    AppendU32(blob, 1);
    AppendU32(blob, 1);
    AppendU16(blob, port);
    AppendString(blob, host);
    AppendString(blob, realm);
    AppendString(blob, user);
    AppendString(blob, pass);
    return blob;
}

void CheckBeforeInit() {
    HttpConnectionStat connStat;
    std::memset(&connStat, 0x5A, sizeof(connStat));
    Require(sceHttpDbgGetConnectionStat(-1, &connStat) == InvalidId, "dbg get connection stat before init");
    for (const std::uint32_t word : connStat.words) Require(word == 0x5A5A5A5Au, "conn stat untouched on error");

    HttpRequestStat reqStat;
    std::memset(&reqStat, 0xA5, sizeof(reqStat));
    Require(sceHttpDbgGetRequestStat(-1, &reqStat) == InvalidId, "dbg get request stat before init");
    for (const std::uint32_t word : reqStat.words) Require(word == 0xA5A5A5A5u, "req stat untouched on error");

    std::uint32_t count = 99;
    std::size_t clSize = 88;
    char clBuf[16] = "sentinel";
    Require(sceHttpRequestGetAllHeaders(0, nullptr, &count, clBuf, &clSize) == InvalidId, "get all headers before init");
    Require(count == 99 && clSize == 88 && std::strcmp(clBuf, "sentinel") == 0, "get all headers outputs untouched");

    Require(sceHttpAddRequestHeaderRaw(0, "A: b", 0) == InvalidValue, "add raw header id 0 returns invalid value");
    Require(sceHttpAddRequestHeaderRaw(-1, "A: b", 0) == InvalidValue, "add raw header negative id returns invalid value");
    Require(sceHttpAddRequestHeaderRaw(1, "A: b", 0) == BeforeInit, "add raw header positive id before init");

    std::size_t required = 55;
    Require(sceHttpAuthCacheExport(1, nullptr, 0, &required) == BeforeInit && required == 55, "auth cache export before init");
    Require(sceHttpAuthCacheImport(1, "APS5AC1\0\0\0\0\0", 12) == BeforeInit, "auth cache import before init");

    Require(sceHttpDbgShowConnectionStat() == 0, "show connection stat before init");
    Require(sceHttpDbgShowRequestStat() == 0, "show request stat before init");
    Require(sceHttpDbgShowMemoryPoolStat() == 0, "show memory pool stat before init");
    Require(sceHttpDbgShowStat() == 0, "show stat before init");
}

void CheckRawHeadersAndGetAll() {
    const int ctx = sceHttpInit_nid_postfix(0, 0, 0x10000);
    Require(ctx > 0, "init");
    const int tmpl = sceHttpCreateTemplate(ctx, "exports-test", 2, 0);
    Require(tmpl > 0, "template");
    Require(sceHttpRemoveRequestHeader(tmpl, "User-Agent") == 0, "remove the template User-Agent header");
    Require(sceHttpAddRequestHeaderRaw(tmpl, "X-Template: inherited", 0) == 0, "add raw header on template");

    const int conn = sceHttpCreateConnectionWithURL(tmpl, "http://example.com/", 1);
    Require(conn > 0, "connection");
    Require(sceHttpAddRequestHeaderRaw(conn, "X-Conn:   from-conn \t\r\n", 0) == 0, "add raw header on connection");

    const int req = sceHttpCreateRequestWithURL(conn, 0, "http://example.com/path", 12345);
    Require(req > 0, "request");

    Require(sceHttpAddRequestHeaderRaw(req, "X-Custom: first", 0) == 0, "add raw header mode 0");
    Require(sceHttpAddRequestHeaderRaw(req, "x-custom: replaced", 0) == 0, "overwrite header case-insensitive");
    Require(sceHttpAddRequestHeaderRaw(req, "X-Custom: appended", 1) == 0, "append header mode 1");
    Require(sceHttpAddRequestHeader(req, "X-Pair", "pair-val", 0) == 0, "add pair header");

    std::uint32_t headerCount = 0;
    std::size_t clSize = 0;
    Require(sceHttpRequestGetAllHeaders(req, nullptr, &headerCount, nullptr, &clSize) == 0, "query header count and cl size");
    Require(headerCount == 5, "expected 5 headers");
    Require(clSize == 6, "content length 12345 plus NUL is 6");

    std::vector<HttpRequestHeader> headers(headerCount);
    std::uint32_t cap = headerCount;
    char clBuf[16]{};
    std::size_t clCap = sizeof(clBuf);
    Require(sceHttpRequestGetAllHeaders(req, headers.data(), &cap, clBuf, &clCap) == 0, "fetch all headers");
    Require(cap == 5 && clCap == 6 && std::strcmp(clBuf, "12345") == 0, "fetched counts and content length");
    Require(std::strcmp(headers[0].name, "X-Template") == 0 && std::strcmp(headers[0].value, "inherited") == 0, "inherited template header");
    Require(std::strcmp(headers[1].name, "X-Conn") == 0 && std::strcmp(headers[1].value, "from-conn") == 0, "inherited conn header trimmed");
    Require(std::strcmp(headers[2].name, "x-custom") == 0 && std::strcmp(headers[2].value, "replaced") == 0, "overwritten header");
    Require(std::strcmp(headers[3].name, "X-Custom") == 0 && std::strcmp(headers[3].value, "appended") == 0, "appended header");
    Require(std::strcmp(headers[4].name, "X-Pair") == 0 && std::strcmp(headers[4].value, "pair-val") == 0, "pair header");

    Require(sceHttpRemoveRequestHeader(req, "x-pair") == 0, "remove header case-insensitive");
    Require(sceHttpAddRequestHeaderRaw(req, "x-custom: after-snapshot", 0) == 0, "overwrite header after snapshot");
    Require(sceHttpSetRequestContentLength(req, 9999999) == 0, "update content length");
    Require(sceHttpRequestGetAllHeaders(req, nullptr, &headerCount, nullptr, &clSize) == 0, "requery after remove");
    Require(headerCount == 3 && clSize == 8, "updated count and cl size");
    Require(std::strcmp(headers[2].name, "x-custom") == 0 && std::strcmp(headers[2].value, "replaced") == 0, "previous snapshot pointer stays valid after overwrite");
    Require(std::strcmp(headers[4].name, "X-Pair") == 0 && std::strcmp(headers[4].value, "pair-val") == 0, "previous snapshot pointer stays valid after removal");

    std::uint32_t smallCap = 2;
    Require(sceHttpRequestGetAllHeaders(req, headers.data(), &smallCap, nullptr, nullptr) == OutOfSize && smallCap == 3, "short header buffer");
    Require(std::strcmp(headers[4].value, "pair-val") == 0, "short buffer error preserves previous snapshot");
    std::size_t smallClCap = 3;
    cap = 3;
    Require(sceHttpRequestGetAllHeaders(req, headers.data(), &cap, clBuf, &smallClCap) == OutOfSize && smallClCap == 8, "short content length buffer");
    Require(std::strcmp(headers[4].value, "pair-val") == 0, "short content length error preserves previous snapshot");

    Require(sceHttpAddRequestHeaderRaw(req, nullptr, 0) == InvalidValue, "null raw header");
    Require(sceHttpAddRequestHeaderRaw(req, "NoColon", 0) == InvalidValue, "missing colon");
    Require(sceHttpAddRequestHeaderRaw(req, ": empty-name", 0) == InvalidValue, "empty name");
    Require(sceHttpAddRequestHeaderRaw(req, "Bad Name: val", 0) == InvalidValue, "space in name");
    Require(sceHttpAddRequestHeaderRaw(req, "X-Line: a\r\nX-Inject: b", 0) == InvalidValue, "embedded newline");
    Require(sceHttpAddRequestHeaderRaw(req, "X-Mode: val", 2) == InvalidValue, "invalid mode 2");
    Require(sceHttpAddRequestHeaderRaw(req, "X-Mode: val", -1) == InvalidValue, "invalid mode -1");
    Require(sceHttpAddRequestHeaderRaw(UnknownId, "X-Ok: val", 0) == InvalidId, "unknown id");
    Require(sceHttpAddRequestHeaderRaw(ctx, "X-Ok: val", 0) == InvalidId, "context id is not template/conn/req");

    auto* const unmapped = reinterpret_cast<void*>(0x10);
    RequireErrno(sceHttpAddRequestHeaderRaw(req, static_cast<const char*>(unmapped), 0), InvalidValue, "unmapped raw header");

    Require(sceHttpRequestGetAllHeaders(tmpl, nullptr, &headerCount, nullptr, nullptr) == InvalidId, "template id rejected");
    Require(sceHttpRequestGetAllHeaders(conn, nullptr, &headerCount, nullptr, nullptr) == InvalidId, "connection id rejected");
    Require(sceHttpRequestGetAllHeaders(UnknownId, nullptr, &headerCount, nullptr, nullptr) == InvalidId, "unknown id rejected");
    Require(sceHttpRequestGetAllHeaders(req, nullptr, nullptr, nullptr, nullptr) == InvalidValue, "null headerCount rejected");
    Require(sceHttpRequestGetAllHeaders(req, nullptr, &headerCount, clBuf, nullptr) == InvalidValue, "cl buffer without cl size rejected");

    RequireErrno(sceHttpRequestGetAllHeaders(req, nullptr, static_cast<std::uint32_t*>(unmapped), nullptr, nullptr), InvalidValue, "unmapped headerCount");
    RequireErrno(sceHttpRequestGetAllHeaders(req, static_cast<HttpRequestHeader*>(unmapped), &cap, nullptr, nullptr), InvalidValue, "unmapped headers array");
    RequireErrno(sceHttpRequestGetAllHeaders(req, nullptr, &headerCount, nullptr, static_cast<std::size_t*>(unmapped)), InvalidValue, "unmapped clSize");
    cap = 4;
    clCap = sizeof(clBuf);
    RequireErrno(sceHttpRequestGetAllHeaders(req, headers.data(), &cap, static_cast<char*>(unmapped), &clCap), InvalidValue, "unmapped cl buffer");

    Require(sceHttpDeleteRequest(req) == 0, "delete request");
    Require(sceHttpRequestGetAllHeaders(req, nullptr, &headerCount, nullptr, nullptr) == InvalidId, "deleted request rejected");
    Require(sceHttpAddRequestHeaderRaw(req, "X-After: del", 0) == InvalidId, "deleted request raw header rejected");

    Require(sceHttpDeleteConnection(conn) == 0 && sceHttpDeleteTemplate(tmpl) == 0 && sceHttpTerm_nid_postfix(ctx) == 0, "cleanup");
}

void CheckAuthCacheExportImport() {
    const int ctx1 = sceHttpInit_nid_postfix(0, 0, 0x10000);
    const int ctx2 = sceHttpInit_nid_postfix(0, 0, 0x10000);
    Require(ctx1 > 0 && ctx2 > 0, "init two contexts");

    std::size_t emptySize = 0;
    Require(sceHttpAuthCacheExport(ctx1, nullptr, 0, &emptySize) == 0 && emptySize == 12, "empty auth cache size query");
    std::vector<std::uint8_t> emptyBlob(emptySize, 0xCC);
    std::size_t written = 0;
    Require(sceHttpAuthCacheExport(ctx1, emptyBlob.data(), emptyBlob.size(), &written) == 0 && written == 12, "empty auth cache export");

    const auto populated = BuildAuthBlob("auth.example.com", 443, "API", "alice", "secret");
    Require(sceHttpAuthCacheImport(ctx1, populated.data(), populated.size()) == 0, "import populated auth blob");

    std::size_t exportedSize = 0;
    Require(sceHttpAuthCacheExport(ctx1, nullptr, 0, &exportedSize) == 0 && exportedSize == populated.size(), "populated size query");
    std::vector<std::uint8_t> exported(exportedSize, 0);
    Require(sceHttpAuthCacheExport(ctx1, exported.data(), exported.size(), &written) == 0 && written == exportedSize, "populated export");
    Require(exported == populated, "round-trip auth blob matches");

    std::size_t ctx2Size = 0;
    Require(sceHttpAuthCacheExport(ctx2, nullptr, 0, &ctx2Size) == 0 && ctx2Size == 12, "contexts keep separate auth caches");
    Require(sceHttpAuthCacheImport(ctx2, exported.data(), exported.size()) == 0, "import into second context");
    Require(sceHttpAuthCacheExport(ctx2, nullptr, 0, &ctx2Size) == 0 && ctx2Size == populated.size(), "second context now populated");

    std::vector<std::uint8_t> small(populated.size() - 1);
    std::size_t needed = 0;
    Require(sceHttpAuthCacheExport(ctx1, small.data(), small.size(), &needed) == OutOfSize && needed == populated.size(), "short export buffer");

    auto corrupted = populated;
    corrupted[0] ^= 0xff;
    Require(sceHttpAuthCacheImport(ctx1, corrupted.data(), corrupted.size()) == InvalidValue, "bad magic rejected");
    Require(sceHttpAuthCacheImport(ctx1, populated.data(), populated.size() - 1) == InvalidValue, "truncated blob rejected");
    Require(sceHttpAuthCacheImport(ctx1, nullptr, populated.size()) == InvalidValue, "null import buffer rejected");
    Require(sceHttpAuthCacheImport(ctx1, populated.data(), std::numeric_limits<std::size_t>::max()) == OutOfSize, "oversized import rejected");
    Require(sceHttpAuthCacheExport(ctx1, nullptr, 0, &exportedSize) == 0 && exportedSize == populated.size(), "failed imports leave cache intact");

    Require(sceHttpAuthCacheFlush(ctx1) == 0, "flush auth cache");
    Require(sceHttpAuthCacheExport(ctx1, nullptr, 0, &exportedSize) == 0 && exportedSize == 12, "flush empties auth cache");

    Require(sceHttpAuthCacheExport(UnknownId, nullptr, 0, &needed) == InvalidId, "unknown context export");
    Require(sceHttpAuthCacheImport(UnknownId, emptyBlob.data(), emptyBlob.size()) == InvalidId, "unknown context import");
    Require(sceHttpAuthCacheExport(ctx1, emptyBlob.data(), emptyBlob.size(), nullptr) == InvalidValue, "null requiredSize");

    auto* const unmapped = reinterpret_cast<void*>(0x10);
    RequireErrno(sceHttpAuthCacheExport(ctx1, nullptr, 0, static_cast<std::size_t*>(unmapped)), InvalidValue, "unmapped requiredSize");
    RequireErrno(sceHttpAuthCacheExport(ctx1, unmapped, emptyBlob.size(), &needed), InvalidValue, "unmapped export buffer");
    RequireErrno(sceHttpAuthCacheImport(ctx1, unmapped, emptyBlob.size()), InvalidValue, "unmapped import buffer");

    Require(sceHttpTerm_nid_postfix(ctx1) == 0, "term ctx1");
    Require(sceHttpAuthCacheExport(ctx1, nullptr, 0, &needed) == InvalidId, "terminated context export");
    Require(sceHttpAuthCacheImport(ctx1, emptyBlob.data(), emptyBlob.size()) == InvalidId, "terminated context import");
    Require(sceHttpTerm_nid_postfix(ctx2) == 0, "term ctx2");
    Require(sceHttpAuthCacheExport(ctx2, nullptr, 0, &needed) == BeforeInit, "export after last term");
}

void CheckDbgStats() {
    const int ctx = sceHttpInit_nid_postfix(0, 0, 0x20000);
    const int tmpl = sceHttpCreateTemplate(ctx, "dbg-test", 2, 0);
    const int conn = sceHttpCreateConnectionWithURL(tmpl, "http://example.com/", 1);
    const int req = sceHttpCreateRequestWithURL(conn, 0, "http://example.com/a", 0);
    Require(ctx > 0 && tmpl > 0 && conn > 0 && req > 0, "create hierarchy");

    HttpConnectionStat connStat;
    std::memset(&connStat, 0x5A, sizeof(connStat));
    Require(sceHttpDbgGetConnectionStat(conn, &connStat) == 0, "dbg get connection stat");
    for (const std::uint32_t word : connStat.words) Require(word == 0, "conn stat zeroed");

    HttpRequestStat reqStat;
    std::memset(&reqStat, 0xA5, sizeof(reqStat));
    Require(sceHttpDbgGetRequestStat(req, &reqStat) == 0, "dbg get request stat");
    for (const std::uint32_t word : reqStat.words) Require(word == 0, "req stat zeroed");

    std::memset(&connStat, 0x5A, sizeof(connStat));
    Require(sceHttpDbgGetConnectionStat(tmpl, &connStat) == InvalidId, "template rejected by conn stat");
    Require(sceHttpDbgGetConnectionStat(req, &connStat) == InvalidId, "request rejected by conn stat");
    Require(sceHttpDbgGetConnectionStat(UnknownId, &connStat) == InvalidId, "unknown rejected by conn stat");
    for (const std::uint32_t word : connStat.words) Require(word == 0x5A5A5A5Au, "conn stat untouched on invalid id");

    std::memset(&reqStat, 0xA5, sizeof(reqStat));
    Require(sceHttpDbgGetRequestStat(tmpl, &reqStat) == InvalidId, "template rejected by req stat");
    Require(sceHttpDbgGetRequestStat(conn, &reqStat) == InvalidId, "connection rejected by req stat");
    Require(sceHttpDbgGetRequestStat(UnknownId, &reqStat) == InvalidId, "unknown rejected by req stat");
    for (const std::uint32_t word : reqStat.words) Require(word == 0xA5A5A5A5u, "req stat untouched on invalid id");

    Require(sceHttpDbgGetConnectionStat(conn, nullptr) == InvalidValue, "null conn stat rejected");
    Require(sceHttpDbgGetRequestStat(req, nullptr) == InvalidValue, "null req stat rejected");

    auto* const unmapped = reinterpret_cast<void*>(0x10);
    RequireErrno(sceHttpDbgGetConnectionStat(conn, static_cast<HttpConnectionStat*>(unmapped)), InvalidValue, "unmapped conn stat");
    RequireErrno(sceHttpDbgGetRequestStat(req, static_cast<HttpRequestStat*>(unmapped)), InvalidValue, "unmapped req stat");

    Require(sceHttpDbgShowMemoryPoolStat() == 0, "show memory pool stat live");
    Require(sceHttpDbgShowConnectionStat() == 0, "show connection stat live");
    Require(sceHttpDbgShowRequestStat() == 0, "show request stat live");
    Require(sceHttpDbgShowStat() == 0, "show stat live");

    Require(sceHttpDeleteRequest(req) == 0, "delete req");
    Require(sceHttpDbgGetRequestStat(req, &reqStat) == InvalidId, "deleted request rejected");
    Require(sceHttpDeleteConnection(conn) == 0, "delete conn");
    Require(sceHttpDbgGetConnectionStat(conn, &connStat) == InvalidId, "deleted connection rejected");
    Require(sceHttpDeleteTemplate(tmpl) == 0 && sceHttpTerm_nid_postfix(ctx) == 0, "cleanup");

    Require(sceHttpDbgShowStat() == 0, "show stat after term");
}

} // namespace

int main() {
    CheckBeforeInit();
    CheckRawHeadersAndGetAll();
    CheckAuthCacheExportImport();
    CheckDbgStats();
    std::puts("guest_http_exports ok");
    return 0;
}
