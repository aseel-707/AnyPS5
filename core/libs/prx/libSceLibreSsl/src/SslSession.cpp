#include "prx/libSceLibreSsl/include/Api.hpp"
#include "prx/libSceLibreSsl/include/X509Internal.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

static_assert(sizeof(LibreSslCertKey) == 24);
static_assert(offsetof(LibreSslCertKey, privatekey) == 8);
static_assert(sizeof(LibreSslCert) == 256);
static_assert(sizeof(LibreSslSession) == 232);
static_assert(offsetof(LibreSslSession, peer) == 128);
static_assert(offsetof(LibreSslSession, references) == 160);
static_assert(offsetof(LibreSslSession, cipher) == 168);
static_assert(offsetof(LibreSslSession, tlsextHostname) == 192);
static_assert(offsetof(LibreSslSession, internal) == 224);

namespace {

struct ErrnoGuard {
    int saved = errno;
    ~ErrnoGuard() { errno = saved; }
};

template <typename T>
T LoadGuest(const T* source, const char* function) {
    T value{};
    const ErrnoGuard guard;
    if (!GuestCopyIn_nid_no_patch(&value, source, sizeof(T)))
        throw std::invalid_argument(std::string(function) + ": unreadable guest memory");
    return value;
}

template <typename T>
void StoreGuest(T* destination, const T& value, const char* function) {
    const ErrnoGuard guard;
    if (!GuestCopyOut_nid_no_patch(destination, &value, sizeof(T)))
        throw std::invalid_argument(std::string(function) + ": unwritable guest memory");
}

int AdjustSessionReferences(LibreSslSession* session, int delta, const char* function) {
    int* refPtr = &session->references;
    const ErrnoGuard guard;
    const GuestArena::HostWrite write(refPtr, sizeof(*refPtr));
    if (!write.Open() || !GuestWritable_nid_no_patch(refPtr, sizeof(*refPtr)))
        throw std::invalid_argument(std::string(function) + ": unwritable session references");
    return std::atomic_ref<int>(*refPtr).fetch_add(delta, std::memory_order_acq_rel);
}

const LibreSslSsl& Connection(const LibreSslSsl* ssl, const char* function) {
    if (!ssl) GuestFault_nid_no_patch(function);
    return *ssl;
}

LibreSslSession* Session(const LibreSslSsl* ssl, const char* function) {
    return static_cast<LibreSslSession*>(Connection(ssl, function).session);
}

const LibreSslCertKey* CurrentKey(const LibreSslSsl* ssl, const char* function) {
    const LibreSslCert* cert = static_cast<const LibreSslCert*>(Connection(ssl, function).cert);
    if (!cert) return nullptr;
    if (!cert->key) GuestFault_nid_no_patch(function);
    return cert->key;
}

}

extern "C" {

LibreSslSession* APS5_VABI SSL_get_session_nid_postfix(const LibreSslSsl* ssl) {
    return Session(ssl, __func__);
}

LibreSslSession* APS5_VABI SSL_get1_session_nid_postfix(LibreSslSsl* ssl) {
    if (!ssl) GuestFault_nid_no_patch(__func__);
    auto* session = static_cast<LibreSslSession*>(LoadGuest(ssl, __func__).session);
    if (!session) return nullptr;
    AdjustSessionReferences(session, 1, __func__);
    return session;
}

void LibreSslClearSession_nid_no_patch(LibreSslSsl* ssl) {
    const LibreSslSsl copy = LoadGuest(ssl, __func__);
    if (!copy.session) return;
    // Clear the field first, so a fault leaves the SSL still owning its session.
    void* const nullSession = nullptr;
    StoreGuest(reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(ssl) + offsetof(LibreSslSsl, session)), nullSession, __func__);
    SSL_SESSION_free_nid_postfix(static_cast<LibreSslSession*>(copy.session));
}

int APS5_VABI SSL_set_session_nid_postfix(LibreSslSsl* ssl, LibreSslSession* session) {
    if (!ssl) APS5_INVALID_ARG_EX;
    if (!session) {
        LibreSslClearSession_nid_no_patch(ssl);
        return 1;
    }
    const LibreSslSsl copy = LoadGuest(ssl, __func__);
    const LibreSslSession sessionCopy = LoadGuest(session, __func__);
    auto* const sessionField = reinterpret_cast<void**>(reinterpret_cast<unsigned char*>(ssl) + offsetof(LibreSslSsl, session));
    auto* const verifyField = reinterpret_cast<std::int64_t*>(reinterpret_cast<unsigned char*>(ssl) + offsetof(LibreSslSsl, verifyResult));
    // Write the current values back first: a fault here happens before any ownership change.
    StoreGuest(sessionField, copy.session, __func__);
    StoreGuest(verifyField, copy.verifyResult, __func__);
    AdjustSessionReferences(session, 1, __func__);
    void* const adopted = session;
    StoreGuest(sessionField, adopted, __func__);
    StoreGuest(verifyField, sessionCopy.verifyResult, __func__);
    if (copy.session) SSL_SESSION_free_nid_postfix(static_cast<LibreSslSession*>(copy.session));
    return 1;
}

void APS5_VABI SSL_SESSION_free_nid_postfix(LibreSslSession* session) {
    if (!session) return;
    const LibreSslSession copy = LoadGuest(session, __func__);
    if (AdjustSessionReferences(session, -1, __func__) - 1 > 0) return;
    if (copy.peer) X509_free_nid_postfix(copy.peer);
    if (copy.ciphers) {
        const LibreSslStack ciphers = LoadGuest(copy.ciphers, __func__);
        free_nid_postfix(ciphers.data);
        free_nid_postfix(copy.ciphers);
    }
    free_nid_postfix(copy.tlsextHostname);
    free_nid_postfix(copy.tlsextTick);
    if (copy.internal) {
        const LibreSslSessionInternal internal = LoadGuest(copy.internal, __func__);
        if (internal.sessCert) {
            const LibreSslSessCert sessCert = LoadGuest(internal.sessCert, __func__);
            if (sessCert.certChain)
                sk_pop_free_nid_postfix(sessCert.certChain, reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
            free_nid_postfix(internal.sessCert);
        }
        if (internal.exData.stack) {
            const auto exStack = LoadGuest(static_cast<const LibreSslStack*>(internal.exData.stack), __func__);
            free_nid_postfix(exStack.data);
            free_nid_postfix(internal.exData.stack);
        }
        free_nid_postfix(internal.tlsextEcpointformatlist);
        free_nid_postfix(internal.tlsextSupportedgroups);
        free_nid_postfix(copy.internal);
    }
    free_nid_postfix(session);
}

LibreSslX509* APS5_VABI SSL_get_peer_certificate_nid_postfix(const LibreSslSsl* ssl) {
    if (!ssl) return nullptr;
    const LibreSslSsl sslCopy = LoadGuest(ssl, __func__);
    if (!sslCopy.session) return nullptr;
    const auto sessionCopy = LoadGuest(static_cast<const LibreSslSession*>(sslCopy.session), __func__);
    if (!sessionCopy.peer) return nullptr;
    LibreSslX509UpRef_nid_no_patch(sessionCopy.peer);
    return sessionCopy.peer;
}

LibreSslStack* APS5_VABI SSL_get_peer_cert_chain_nid_postfix(const LibreSslSsl* ssl) {
    if (!ssl) return nullptr;
    const LibreSslSsl sslCopy = LoadGuest(ssl, __func__);
    if (!sslCopy.session) return nullptr;
    const auto sessionCopy = LoadGuest(static_cast<const LibreSslSession*>(sslCopy.session), __func__);
    if (!sessionCopy.internal) return nullptr;
    const LibreSslSessionInternal internal = LoadGuest(sessionCopy.internal, __func__);
    if (!internal.sessCert) return nullptr;
    const LibreSslSessCert sessCert = LoadGuest(internal.sessCert, __func__);
    return sessCert.certChain;
}

const void* APS5_VABI SSL_get_current_cipher_nid_postfix(const LibreSslSsl* ssl) {
    const LibreSslSession* session = Session(ssl, __func__);
    return session ? session->cipher : nullptr;
}

void* APS5_VABI SSL_get_certificate_nid_postfix(const LibreSslSsl* ssl) {
    const LibreSslCertKey* key = CurrentKey(ssl, __func__);
    return key ? key->x509 : nullptr;
}

void* APS5_VABI SSL_get_privatekey_nid_postfix(const LibreSslSsl* ssl) {
    const LibreSslCertKey* key = CurrentKey(ssl, __func__);
    return key ? key->privatekey : nullptr;
}

}
