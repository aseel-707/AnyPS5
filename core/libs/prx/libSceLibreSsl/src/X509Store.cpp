#include "prx/libSceLibreSsl/libSceLibreSsl.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libSceLibreSsl/include/SslInternal.hpp"
#include "prx/libSceLibreSsl/include/X509Internal.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

static_assert(sizeof(LibreSslX509VerifyParamId) == 56);
static_assert(offsetof(LibreSslX509VerifyParamId, hostFlags) == 8);
static_assert(offsetof(LibreSslX509VerifyParamId, peerName) == 16);
static_assert(offsetof(LibreSslX509VerifyParamId, ip) == 40);
static_assert(sizeof(LibreSslX509VerifyParam) == 64);
static_assert(offsetof(LibreSslX509VerifyParam, flags) == 24);
static_assert(offsetof(LibreSslX509VerifyParam, purpose) == 32);
static_assert(offsetof(LibreSslX509VerifyParam, depth) == 40);
static_assert(offsetof(LibreSslX509VerifyParam, policies) == 48);
static_assert(offsetof(LibreSslX509VerifyParam, id) == 56);
static_assert(sizeof(LibreSslX509Store) == 136);
static_assert(offsetof(LibreSslX509Store, objects) == 8);
static_assert(offsetof(LibreSslX509Store, lookupMethods) == 16);
static_assert(offsetof(LibreSslX509Store, param) == 24);
static_assert(offsetof(LibreSslX509Store, callbacks) == 32);
static_assert(offsetof(LibreSslX509Store, exData) == 120);
static_assert(offsetof(LibreSslX509Store, references) == 128);
static_assert(sizeof(LibreSslX509LookupMethod) == 80);
static_assert(offsetof(LibreSslX509LookupMethod, shutdown) == 32);
static_assert(offsetof(LibreSslX509LookupMethod, ctrl) == 40);
static_assert(sizeof(LibreSslX509Lookup) == 32);
static_assert(offsetof(LibreSslX509Lookup, method) == 8);
static_assert(offsetof(LibreSslX509Lookup, methodData) == 16);
static_assert(offsetof(LibreSslX509Lookup, storeContext) == 24);

namespace {

std::mutex storeObjectsMutex;

constexpr int MinimumNodes = 4;
constexpr int X509Library = 11;
constexpr int AnyFunction = 0xfff;
constexpr int MallocFailure = 65;
constexpr int CertAlreadyInHashTable = 101;
constexpr std::uint64_t PolicyCheck = 0x80;
constexpr std::uint64_t PolicyMask = 0x80 | 0x100 | 0x200 | 0x400;

using Compare = int (APS5_VABI*)(const void*, const void*);

struct Stack {
    std::int32_t num;
    char** data;
    std::int32_t sorted;
    std::int32_t numAlloc;
    Compare comp;
};

static_assert(sizeof(Stack) == 32);
static_assert(offsetof(Stack, data) == 8);
static_assert(offsetof(Stack, numAlloc) == 20);
static_assert(offsetof(Stack, comp) == 24);

char** Elements(const Stack* stack, const char* function);

const LibreSslX509* ObjectCertificate(const LibreSslX509Object* object, const char* function) {
    if (!object) throw std::invalid_argument(std::string(function) + ": null store object");
    const auto* certificate = static_cast<const LibreSslX509*>(object->data);
    if (!certificate) throw std::invalid_argument(std::string(function) + ": null object certificate");
    return certificate;
}

const LibreSslX509CertInfo& ObjectCertificateInfo(const LibreSslX509Object* object, const char* function) {
    const auto* info = static_cast<const LibreSslX509CertInfo*>(ObjectCertificate(object, function)->certificateInfo);
    if (!info) throw std::invalid_argument(std::string(function) + ": null object certificate info");
    return *info;
}

const LibreSslX509Crl& ObjectCrl(const LibreSslX509Object* object, const char* function) {
    if (!object) throw std::invalid_argument(std::string(function) + ": null store object");
    const auto* crl = static_cast<const LibreSslX509Crl*>(object->data);
    if (!crl) throw std::invalid_argument(std::string(function) + ": null object CRL");
    return *crl;
}

const LibreSslX509Name& ObjectName(const LibreSslX509Object* object, const char* function) {
    const bool revocationList = object->type == LibreSslX509LookupCrl;
    const char* role = revocationList ? "issuer" : "subject";
    const auto* name = static_cast<const LibreSslX509Name*>(
        revocationList ? ObjectCrl(object, function).crl->issuer : ObjectCertificateInfo(object, function).subject);
    if (!name) throw std::invalid_argument(std::string(function) + ": null object " + role + " name");
    if (name->canonEnclen < 0)
        throw std::invalid_argument(std::string(function) + ": negative canonical encoding length");
    if (!name->canonEnc && name->canonEnclen != 0)
        throw std::invalid_argument(std::string(function) + ": " + role + " name without a canonical encoding");
    return *name;
}

int CompareObjectsImpl(const LibreSslX509Object* first, const LibreSslX509Object* second, const char* function) {
    if (first->type != second->type) return first->type < second->type ? -1 : 1;
    if (first->type == LibreSslX509LookupCrl) {
        const LibreSslX509Crl& firstCrl = ObjectCrl(first, function);
        const LibreSslX509Crl& secondCrl = ObjectCrl(second, function);
        const bool firstHasInfo = firstCrl.crl != nullptr;
        const bool secondHasInfo = secondCrl.crl != nullptr;
        if (firstHasInfo != secondHasInfo) return firstHasInfo ? 1 : -1;
        if (!firstHasInfo) return LibreSslX509CrlCompare_nid_no_patch(&firstCrl, &secondCrl);
    } else if (first->type != LibreSslX509LookupX509)
        throw std::invalid_argument(std::string(function) + ": unsupported object type");
    const auto& firstSubject = ObjectName(first, function);
    const auto& secondSubject = ObjectName(second, function);
    if (firstSubject.canonEnclen != secondSubject.canonEnclen)
        return firstSubject.canonEnclen < secondSubject.canonEnclen ? -1 : 1;
    if (firstSubject.canonEnclen == 0) return 0;
    return std::memcmp(firstSubject.canonEnc, secondSubject.canonEnc, static_cast<std::size_t>(firstSubject.canonEnclen));
}

bool SameCertificate(const LibreSslX509Object* first, const LibreSslX509Object* second, const char* function) {
    if (first->type == LibreSslX509LookupCrl) {
        const LibreSslX509Crl& firstCrl = ObjectCrl(first, function);
        const LibreSslX509Crl& secondCrl = ObjectCrl(second, function);
        if (firstCrl.crl != nullptr && secondCrl.crl != nullptr)
            return std::memcmp(firstCrl.sha1Hash, secondCrl.sha1Hash, sizeof(firstCrl.sha1Hash)) == 0;
        return LibreSslX509CrlSame_nid_no_patch(&firstCrl, &secondCrl);
    }
    const auto& firstEncoding = ObjectCertificateInfo(first, function).enc;
    const auto& secondEncoding = ObjectCertificateInfo(second, function).enc;
    if (firstEncoding.modified != 0 || secondEncoding.modified != 0)
        throw std::invalid_argument(std::string(function) + ": modified certificate info");
    if (firstEncoding.len < 0) throw std::invalid_argument(std::string(function) + ": negative certificate info length");
    if (firstEncoding.len != secondEncoding.len) return false;
    if (firstEncoding.len == 0) return true;
    if (!firstEncoding.enc || !secondEncoding.enc)
        throw std::invalid_argument(std::string(function) + ": certificate info without an encoding");
    return std::memcmp(firstEncoding.enc, secondEncoding.enc, static_cast<std::size_t>(firstEncoding.len)) == 0;
}

int APS5_VABI CompareObjects(const void* first, const void* second) {
    return CompareObjectsImpl(*static_cast<const LibreSslX509Object* const*>(first),
        *static_cast<const LibreSslX509Object* const*>(second), "X509_STORE object comparison");
}

bool FindObject(Stack* stack, const LibreSslX509Object* object) {
    if (!stack || stack->num <= 0) return false;
    char** const elements = Elements(stack, __func__);
    for (int index = 0; index < stack->num; ++index) {
        const auto* element = reinterpret_cast<const LibreSslX509Object*>(elements[index]);
        if (CompareObjectsImpl(element, object, __func__) != 0) continue;
        if (SameCertificate(element, object, __func__)) return true;
    }
    return false;
}

int APS5_VABI LoadFile(LibreSslX509Lookup*, int, const char*, std::int64_t, char**) {
    NotImplemented_nid_no_patch("X509_LOOKUP_file: loading certificates and CRLs from a file");
    return 0;
}

LibreSslX509LookupMethod fileLookup{"Load file into cache", nullptr, nullptr, nullptr, nullptr,
    reinterpret_cast<void*>(LoadFile), nullptr, nullptr, nullptr, nullptr};

Stack* NewStack(Compare compare) {
    auto* stack = static_cast<Stack*>(malloc_nid_postfix(sizeof(Stack)));
    if (!stack) return nullptr;
    stack->data = static_cast<char**>(malloc_nid_postfix(sizeof(char*) * MinimumNodes));
    if (!stack->data) {
        free_nid_postfix(stack);
        return nullptr;
    }
    std::fill_n(stack->data, MinimumNodes, nullptr);
    stack->comp = compare;
    stack->numAlloc = MinimumNodes;
    stack->num = 0;
    stack->sorted = 0;
    return stack;
}

void FreeStack(Stack* stack) {
    if (!stack) return;
    free_nid_postfix(stack->data);
    free_nid_postfix(stack);
}

char** Elements(const Stack* stack, const char* function) {
    if (!stack->data) throw std::invalid_argument(std::string(function) + ": null element array");
    return stack->data;
}

bool Push(Stack* stack, void* element, const char* function) {
    if (!stack) return false;
    if (stack->numAlloc <= 0 || stack->num < 0) throw std::invalid_argument(std::string(function) + ": invalid stack size");
    if (stack->numAlloc <= stack->num + 1) {
        auto* grown = static_cast<char**>(realloc_nid_postfix(stack->data, static_cast<std::size_t>(stack->numAlloc) * 2 * sizeof(char*)));
        if (!grown) return false;
        stack->data = grown;
        stack->numAlloc *= 2;
    }
    stack->data[stack->num] = static_cast<char*>(element);
    ++stack->num;
    stack->sorted = 0;
    return true;
}

using LookupCallback = int (APS5_VABI*)(LibreSslX509Lookup*);
using LookupFree = void (APS5_VABI*)(LibreSslX509Lookup*);

void FreeLookup(LibreSslX509Lookup* lookup, bool shutdown, const char* function) {
    if (!lookup) {
        if (shutdown) GuestFault_nid_no_patch(function);
        return;
    }
    const auto* method = lookup->method;
    if (shutdown && method && method->shutdown) reinterpret_cast<LookupCallback>(method->shutdown)(lookup);
    if (method && method->free) reinterpret_cast<LookupFree>(method->free)(lookup);
    free_nid_postfix(lookup);
}

bool HoldsElements(const Stack* stack, const char* function) {
    if (!stack || stack->num <= 0) return false;
    char** const elements = Elements(stack, function);
    return std::any_of(elements, elements + stack->num, [](const char* element) { return element != nullptr; });
}

void FreeStrings(Stack* stack, const char* function) {
    if (!stack) return;
    if (stack->num > 0) {
        char** const elements = Elements(stack, function);
        std::for_each(elements, elements + stack->num, [](char* element) { free_nid_postfix(element); });
    }
    FreeStack(stack);
}

LibreSslX509VerifyParam* NewVerifyParam() {
    auto* param = static_cast<LibreSslX509VerifyParam*>(calloc_nid_postfix(1, sizeof(LibreSslX509VerifyParam)));
    if (!param) return nullptr;
    auto* id = static_cast<LibreSslX509VerifyParamId*>(calloc_nid_postfix(1, sizeof(LibreSslX509VerifyParamId)));
    if (!id) {
        free_nid_postfix(param);
        return nullptr;
    }
    param->id = id;
    param->depth = -1;
    return param;
}

void FreeVerifyParam(LibreSslX509VerifyParam* param, const char* function) {
    if (!param) return;
    auto* policies = static_cast<Stack*>(param->policies);
    if (policies && policies->num > 0) {
        char** const elements = Elements(policies, function);
        for (int index = 0; index < policies->num; ++index)
            LibreSslAsn1ObjectFree_nid_no_patch(reinterpret_cast<LibreSslAsn1Object*>(elements[index]));
    }
    FreeStack(policies);
    auto* id = param->id;
    if (!id) throw std::invalid_argument(std::string(function) + ": missing verify parameter identity");
    FreeStrings(static_cast<Stack*>(id->hosts), function);
    free_nid_postfix(id->peerName);
    free_nid_postfix(id->email);
    free_nid_postfix(id->ip);
    free_nid_postfix(id);
    free_nid_postfix(param);
}

void CopyGuestBytes(void* destination, const void* source, std::size_t size, const char* function) {
    const bool copied = GuestCopyIn_nid_no_patch(destination, source, size);
    if (!copied) throw std::invalid_argument(std::string(function) + ": unreadable guest memory");
}

template <typename T>
T CopyGuestRecord(const T* source, const char* function) {
    T value {};
    CopyGuestBytes(&value, source, sizeof(T), function);
    return value;
}

template <typename T>
void WriteGuestRecord(T* destination, const std::type_identity_t<T>& value, const char* function) {
    const bool copied = GuestCopyOut_nid_no_patch(destination, &value, sizeof(T));
    if (!copied) throw std::invalid_argument(std::string(function) + ": unwritable guest memory");
}

LibreSslX509Lookup* FindLookup(const Stack* guestStack, const LibreSslX509LookupMethod* method, const char* function) {
    if (!guestStack) return nullptr;
    const Stack stack = CopyGuestRecord(guestStack, function);
    if (stack.num <= 0) return nullptr;
    if (!stack.data) throw std::invalid_argument(std::string(function) + ": null element array");
    char* lookups[512];
    for (int first = 0; first < stack.num;) {
        const int count = std::min<int>(std::size(lookups), stack.num - first);
        CopyGuestBytes(lookups, stack.data + first, static_cast<std::size_t>(count) * sizeof(char*), function);
        for (int index = 0; index < count; ++index) {
            auto* lookup = reinterpret_cast<LibreSslX509Lookup*>(lookups[index]);
            if (!lookup) GuestFault_nid_no_patch(function);
            if (CopyGuestRecord(&lookup->method, function) == method) return lookup;
        }
        first += count;
    }
    return nullptr;
}

bool ReadHostName(const char* name, std::size_t length, std::string& host) {
    constexpr std::uintptr_t Page = 4096;
    const bool counted = length != 0;
    auto address = reinterpret_cast<std::uintptr_t>(name);
    char chunk[Page];
    while (!counted || host.size() < length) {
        std::size_t size = Page - address % Page;
        if (counted) size = std::min<std::size_t>(size, length - host.size());
        const bool copied = GuestCopyIn_nid_no_patch(chunk, reinterpret_cast<const void*>(address), size);
        if (!copied) throw std::invalid_argument("X509_VERIFY_PARAM_set1_host: unreadable host name");
        const auto* end = static_cast<const char*>(std::memchr(chunk, '\0', size));
        host.append(chunk, end ? static_cast<std::size_t>(end - chunk) : size);
        if (end) return !counted;
        address += size;
    }
    return true;
}

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

void AdjustCertReferences(LibreSslX509* certificate, std::int32_t delta, const char* function) {
    auto* const references = reinterpret_cast<std::int32_t*>(
        reinterpret_cast<unsigned char*>(certificate) + offsetof(LibreSslX509, references));
    const ErrnoGuard savedErrno;
    const GuestArena::HostWrite write(references, sizeof(*references));
    if (!write.Open() || !GuestWritable_nid_no_patch(references, sizeof(*references)))
        throw std::invalid_argument(std::string(function) + ": unwritable guest memory");
    std::atomic_ref<std::int32_t>(*references).fetch_add(delta, std::memory_order_relaxed);
}

void AdjustCrlReferences(LibreSslX509Crl* crl, std::int32_t delta, const char* function) {
    auto* const references = reinterpret_cast<std::int32_t*>(
        reinterpret_cast<unsigned char*>(crl) + offsetof(LibreSslX509Crl, references));
    const ErrnoGuard savedErrno;
    const GuestArena::HostWrite write(references, sizeof(*references));
    if (!write.Open() || !GuestWritable_nid_no_patch(references, sizeof(*references)))
        throw std::invalid_argument(std::string(function) + ": unwritable guest memory");
    std::atomic_ref<std::int32_t>(*references).fetch_add(delta, std::memory_order_relaxed);
}

} // namespace

extern "C" {

LibreSslX509VerifyParam* LibreSslNewVerifyParam_nid_no_patch() {
    return NewVerifyParam();
}

void LibreSslFreeVerifyParam_nid_no_patch(LibreSslX509VerifyParam* param, const char* function) {
    FreeVerifyParam(param, function);
}

LibreSslX509Store* APS5_VABI X509_STORE_new_nid_postfix(void) {
    auto* store = static_cast<LibreSslX509Store*>(malloc_nid_postfix(sizeof(LibreSslX509Store)));
    if (!store) return nullptr;
    auto* objects = NewStack(CompareObjects);
    auto* lookupMethods = NewStack(nullptr);
    store->objects = objects;
    store->cache = 1;
    store->lookupMethods = lookupMethods;
    store->param = NewVerifyParam();
    if (!store->param) {
        FreeStack(lookupMethods);
        FreeStack(objects);
        free_nid_postfix(store);
        return nullptr;
    }
    std::fill(std::begin(store->callbacks), std::end(store->callbacks), nullptr);
    store->exData = nullptr;
    store->references = 1;
    return store;
}

void APS5_VABI X509_STORE_free_nid_postfix(LibreSslX509Store* store) {
    if (!store) return;
    const LibreSslX509Store storeCopy = CopyGuestRecord(store, __func__);
    auto* refPtr = reinterpret_cast<std::int32_t*>(reinterpret_cast<unsigned char*>(store) + offsetof(LibreSslX509Store, references));
    if (std::atomic_ref<std::int32_t>(*refPtr).fetch_sub(1) - 1 > 0) return;
    auto* lookupMethods = static_cast<Stack*>(storeCopy.lookupMethods);
    if (lookupMethods && lookupMethods->num > 0) {
        char** const lookups = Elements(lookupMethods, __func__);
        for (int index = 0; index < lookupMethods->num; ++index)
            FreeLookup(reinterpret_cast<LibreSslX509Lookup*>(lookups[index]), true, __func__);
    }
    FreeStack(lookupMethods);
    auto* objects = static_cast<Stack*>(storeCopy.objects);
    if (objects && objects->num > 0) {
        char** const entries = Elements(objects, __func__);
        for (int index = 0; index < objects->num; ++index) {
            auto* object = reinterpret_cast<LibreSslX509Object*>(entries[index]);
            if (!object) continue;
            if (object->type == LibreSslX509LookupX509 && object->data)
                X509_free_nid_postfix(static_cast<LibreSslX509*>(object->data));
            else if (object->type == LibreSslX509LookupCrl && object->data)
                LibreSslX509CrlFree_nid_no_patch(static_cast<LibreSslX509Crl*>(object->data));
            free_nid_postfix(object);
        }
    }
    FreeStack(objects);
    FreeStack(static_cast<Stack*>(storeCopy.exData));
    FreeVerifyParam(storeCopy.param, __func__);
    free_nid_postfix(store);
}

int APS5_VABI X509_STORE_set_flags_nid_postfix(LibreSslX509Store* store, std::uint64_t flags) {
    auto* param = store ? CopyGuestRecord(store, __func__).param : nullptr;
    if (!param) throw std::invalid_argument("X509_STORE_set_flags requires a store and verify parameters");
    auto merged = CopyGuestRecord(&param->flags, __func__) | flags;
    if (flags & PolicyMask) merged |= PolicyCheck;
    WriteGuestRecord(&param->flags, merged, __func__);
    return 1;
}

LibreSslX509LookupMethod* APS5_VABI X509_LOOKUP_file_nid_postfix(void) {
    return &fileLookup;
}

LibreSslX509Lookup* APS5_VABI X509_STORE_add_lookup_nid_postfix(LibreSslX509Store* store, LibreSslX509LookupMethod* method) {
    if (!store) GuestFault_nid_no_patch(__func__);
    auto* lookupMethods = static_cast<Stack*>(CopyGuestRecord(store, __func__).lookupMethods);
    if (auto* existing = FindLookup(lookupMethods, method, __func__)) return existing;
    if (!method) GuestFault_nid_no_patch(__func__);
    const auto guestMethod = CopyGuestRecord(method, __func__);
    auto* lookup = static_cast<LibreSslX509Lookup*>(malloc_nid_postfix(sizeof(LibreSslX509Lookup)));
    if (!lookup) return nullptr;
    lookup->init = 0;
    lookup->skip = 0;
    lookup->method = method;
    lookup->methodData = nullptr;
    lookup->storeContext = nullptr;
    if (guestMethod.newItem && !reinterpret_cast<LookupCallback>(guestMethod.newItem)(lookup)) {
        free_nid_postfix(lookup);
        return nullptr;
    }
    lookup->storeContext = store;
    try {
        if (Push(lookupMethods, lookup, __func__)) return lookup;
    } catch (...) {
        FreeLookup(lookup, false, __func__);
        throw;
    }
    FreeLookup(lookup, false, __func__);
    return nullptr;
}

int APS5_VABI X509_VERIFY_PARAM_set1_host_nid_postfix(LibreSslX509VerifyParam* param, const char* name, std::size_t length) {
    auto* id = param ? CopyGuestRecord(param, __func__).id : nullptr;
    if (!id) throw std::invalid_argument("X509_VERIFY_PARAM_set1_host requires verify parameters");
    std::string host;
    if (name && !ReadHostName(name, length, host)) return 0;
    if (auto* previous = static_cast<Stack*>(CopyGuestRecord(&id->hosts, __func__))) {
        WriteGuestRecord(&id->hosts, nullptr, __func__);
        FreeStrings(previous, __func__);
    }
    if (host.empty()) return 1;
    char* copy = strndup_nid_postfix(host.data(), host.size());
    if (!copy) return 0;
    auto* hosts = NewStack(nullptr);
    if (!hosts) {
        free_nid_postfix(copy);
        return 0;
    }
    if (!Push(hosts, copy, __func__)) {
        free_nid_postfix(copy);
        FreeStack(hosts);
        return 0;
    }
    try {
        WriteGuestRecord(&id->hosts, static_cast<void*>(hosts), __func__);
    } catch (...) {
        FreeStrings(hosts, __func__);
        throw;
    }
    return 1;
}

static int AddCertStatusImpl(LibreSslX509Store* store, LibreSslX509* certificate, const char* caller) {
    if (!certificate) return 0;
    if (!store) GuestFault_nid_no_patch(caller);
    auto* objects = static_cast<Stack*>(CopyGuestRecord(store, caller).objects);
    if (!objects) throw std::invalid_argument("X509_STORE_add_cert: null store objects");
    CopyGuestRecord(certificate, caller);
    auto* object = static_cast<LibreSslX509Object*>(malloc_nid_postfix(sizeof(LibreSslX509Object)));
    if (!object) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
        return 0;
    }
    object->type = LibreSslX509LookupX509;
    object->padding = 0;
    object->data = certificate;
    try {
        AdjustCertReferences(certificate, 1, caller);
    } catch (...) {
        free_nid_postfix(object);
        throw;
    }
    int status = 0;
    try {
        std::lock_guard<std::mutex> lock(storeObjectsMutex);
        if (FindObject(objects, object)) {
            status = 2;
        } else if (Push(objects, object, caller)) {
            status = 1;
        } else {
            LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
        }
    } catch (...) {
        AdjustCertReferences(certificate, -1, caller);
        free_nid_postfix(object);
        throw;
    }
    if (status != 1) {
        AdjustCertReferences(certificate, -1, caller);
        free_nid_postfix(object);
    }
    return status;
}

int LibreSslX509StoreAddCertStatus_nid_no_patch(LibreSslX509Store* store, LibreSslX509* certificate) {
    return AddCertStatusImpl(store, certificate, __func__);
}

int APS5_VABI X509_STORE_add_cert_nid_postfix(LibreSslX509Store* store, LibreSslX509* certificate) {
    const int status = AddCertStatusImpl(store, certificate, __func__);
    if (status == 2) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, CertAlreadyInHashTable);
        return 0;
    }
    return status == 1 ? 1 : 0;
}

static int AddCrlStatusImpl(LibreSslX509Store* store, void* crlPointer, const char* caller) {
    if (!crlPointer) return 0;
    if (!store) GuestFault_nid_no_patch(caller);
    auto* objects = static_cast<Stack*>(CopyGuestRecord(store, caller).objects);
    if (!objects) throw std::invalid_argument("X509_STORE_add_crl: null store objects");
    auto* crl = static_cast<LibreSslX509Crl*>(crlPointer);
    CopyGuestRecord(crl, caller);
    auto* object = static_cast<LibreSslX509Object*>(malloc_nid_postfix(sizeof(LibreSslX509Object)));
    if (!object) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
        return 0;
    }
    object->type = LibreSslX509LookupCrl;
    object->padding = 0;
    object->data = crl;
    try {
        AdjustCrlReferences(crl, 1, caller);
    } catch (...) {
        free_nid_postfix(object);
        throw;
    }
    int status = 0;
    try {
        std::lock_guard<std::mutex> lock(storeObjectsMutex);
        if (FindObject(objects, object)) {
            status = 2;
        } else if (Push(objects, object, caller)) {
            status = 1;
        } else {
            LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
        }
    } catch (...) {
        AdjustCrlReferences(crl, -1, caller);
        free_nid_postfix(object);
        throw;
    }
    if (status != 1) {
        AdjustCrlReferences(crl, -1, caller);
        free_nid_postfix(object);
    }
    return status;
}

int LibreSslX509StoreAddBatch_nid_no_patch(LibreSslX509Store* store, LibreSslX509* const* certs, std::size_t certCount,
                                          void* const* crls, std::size_t crlCount) {
    if (!store) GuestFault_nid_no_patch(__func__);
    auto* objects = static_cast<Stack*>(CopyGuestRecord(store, __func__).objects);
    if (!objects) throw std::invalid_argument("LibreSslX509StoreAddBatch: null store objects");
    std::lock_guard<std::mutex> lock(storeObjectsMutex);
    const int initialNum = CopyGuestRecord(objects, __func__).num;
    std::vector<LibreSslX509Object*> inserted;
    auto rollback = [&]() {
        auto stackCopy = CopyGuestRecord(objects, __func__);
        stackCopy.num = initialNum;
        WriteGuestRecord(objects, stackCopy, __func__);
        for (LibreSslX509Object* obj : inserted) {
            if (obj->type == LibreSslX509LookupX509 && obj->data)
                AdjustCertReferences(static_cast<LibreSslX509*>(obj->data), -1, __func__);
            else if (obj->type == LibreSslX509LookupCrl && obj->data)
                AdjustCrlReferences(static_cast<LibreSslX509Crl*>(obj->data), -1, __func__);
            free_nid_postfix(obj);
        }
        inserted.clear();
    };
    try {
        for (std::size_t i = 0; i < certCount; ++i) {
            LibreSslX509* cert = certs[i];
            if (!cert) continue;
            CopyGuestRecord(cert, __func__);
            auto* object = static_cast<LibreSslX509Object*>(malloc_nid_postfix(sizeof(LibreSslX509Object)));
            if (!object) {
                LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
                rollback();
                return 0;
            }
            object->type = LibreSslX509LookupX509;
            object->padding = 0;
            object->data = cert;
            if (FindObject(objects, object)) {
                free_nid_postfix(object);
                continue;
            }
            AdjustCertReferences(cert, 1, __func__);
            if (!Push(objects, object, __func__)) {
                AdjustCertReferences(cert, -1, __func__);
                free_nid_postfix(object);
                LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
                rollback();
                return 0;
            }
            inserted.push_back(object);
        }
        for (std::size_t i = 0; i < crlCount; ++i) {
            auto* crl = static_cast<LibreSslX509Crl*>(crls[i]);
            if (!crl) continue;
            CopyGuestRecord(crl, __func__);
            auto* object = static_cast<LibreSslX509Object*>(malloc_nid_postfix(sizeof(LibreSslX509Object)));
            if (!object) {
                LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
                rollback();
                return 0;
            }
            object->type = LibreSslX509LookupCrl;
            object->padding = 0;
            object->data = crl;
            if (FindObject(objects, object)) {
                free_nid_postfix(object);
                continue;
            }
            AdjustCrlReferences(crl, 1, __func__);
            if (!Push(objects, object, __func__)) {
                AdjustCrlReferences(crl, -1, __func__);
                free_nid_postfix(object);
                LibreSslPutError_nid_no_patch(X509Library, AnyFunction, MallocFailure);
                rollback();
                return 0;
            }
            inserted.push_back(object);
        }
    } catch (...) {
        rollback();
        throw;
    }
    return 1;
}

int LibreSslX509StoreAddCrlStatus_nid_no_patch(LibreSslX509Store* store, void* crlPointer) {
    return AddCrlStatusImpl(store, crlPointer, __func__);
}

int APS5_VABI X509_STORE_add_crl_nid_postfix(LibreSslX509Store* store, void* crlPointer) {
    const int status = AddCrlStatusImpl(store, crlPointer, __func__);
    if (status == 2) {
        LibreSslPutError_nid_no_patch(X509Library, AnyFunction, CertAlreadyInHashTable);
        return 0;
    }
    return status == 1 ? 1 : 0;
}

int LibreSslX509StoreAddCertificateStrict_nid_no_patch(LibreSslX509Store* store, LibreSslX509* certificate) {
    return X509_STORE_add_cert_nid_postfix(store, certificate);
}

int LibreSslX509StoreAddCertificate_nid_no_patch(LibreSslX509Store* store, LibreSslX509* certificate) {
    return AddCertStatusImpl(store, certificate, "X509_STORE_add_cert") != 0 ? 1 : 0;
}

int LibreSslX509StoreAddCrl_nid_no_patch(LibreSslX509Store* store, LibreSslX509Crl* crl) {
    return AddCrlStatusImpl(store, crl, "X509_STORE_add_crl") != 0 ? 1 : 0;
}

}
