#include "prx/libSceLibreSsl3/include/Api.hpp"
#include "prx/libSceLibreSsl3/include/X509.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace {

void Expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "failed: %s\n", what);
    std::abort();
}

std::unordered_set<void*> allocations;

void* APS5_VABI Allocate_nid_no_patch(std::size_t size) {
    void* result = std::malloc(size ? size : 1);
    Expect(result != nullptr, "malloc");
    Expect(allocations.insert(result).second, "track allocation");
    return result;
}

void APS5_VABI Free_nid_no_patch(void* pointer) {
    if (!pointer) return;
    Expect(allocations.erase(pointer) == 1, "free tracked allocation");
    std::free(pointer);
}

void* APS5_VABI Calloc_nid_no_patch(std::size_t count, std::size_t size) {
    const std::size_t total = count * size;
    void* result = Allocate_nid_no_patch(total);
    if (result && total > 0) std::memset(result, 0, total);
    return result;
}

void* APS5_VABI Reallocate_nid_no_patch(void* pointer, std::size_t size) {
    if (!pointer) return Allocate_nid_no_patch(size);
    Expect(allocations.erase(pointer) == 1, "erase old realloc pointer");
    void* result = std::realloc(pointer, size ? size : 1);
    Expect(result != nullptr, "realloc");
    Expect(allocations.insert(result).second, "track realloc pointer");
    return result;
}

void* APS5_VABI Align_nid_no_patch(std::size_t, std::size_t) { throw std::runtime_error("unexpected aligned alloc"); }
void* APS5_VABI Realign_nid_no_patch(void*, std::size_t, std::size_t) { throw std::runtime_error("unexpected aligned realloc"); }
int APS5_VABI PosixAlign_nid_no_patch(void**, std::size_t, std::size_t) { throw std::runtime_error("unexpected posix_memalign"); }

LibreSsl3EvpPkey* MakeEcPkey() {
    EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(415);
    Expect(ec != nullptr, "EC_KEY_new_by_curve_name");
    Expect(EC_KEY_generate_key_nid_postfix(ec) == 1, "EC_KEY_generate_key");
    LibreSsl3EvpPkey* pkey = EVP_PKEY_new_nid_disambig1_nid_postfix();
    Expect(pkey != nullptr, "EVP_PKEY_new");
    Expect(EVP_PKEY_set1_EC_KEY_nid_postfix(pkey, reinterpret_cast<LibreSsl3EcKey*>(ec)) == 1, "EVP_PKEY_set1_EC_KEY");
    EC_KEY_free_nid_postfix(ec);
    return pkey;
}

void TestX509New() {
    LibreSsl3X509* x509 = X509_new_nid_postfix();
    Expect(x509 != nullptr, "X509_new returns non-null");
    Expect(x509->references == 1, "X509_new initializes reference count to one");
    Expect(X509_up_ref_nid_postfix(x509) == 1, "X509_up_ref succeeds on new certificate");
    Expect(x509->references == 2, "X509_up_ref increments reference count to two");

    auto* cert = reinterpret_cast<LibreSsl3Certificate*>(x509);
    Expect(cert->certInfo != nullptr, "X509_new allocates certInfo");
    Expect(cert->certInfo->issuer == nullptr, "X509_new initializes issuer to null");
    Expect(cert->certInfo->key == nullptr, "X509_new initializes key to null");
    Expect(x509->certInfo->encModified == 1, "X509_new marks encoding modified");

    FreeCertificate_nid_no_patch(x509);
    Expect(allocations.empty(), "TestX509New frees all allocations");
}

void TestX509SetIssuerName() {
    LibreSsl3X509* x509 = X509_new_nid_postfix();
    Expect(x509 != nullptr, "X509_new for issuer test");
    x509->certInfo->encModified = 0;

    int fakeIssuer = 42;
    Expect(X509_set_issuer_name_nid_postfix(nullptr, &fakeIssuer) == 0, "X509_set_issuer_name rejects null x509");
    Expect(X509_set_issuer_name_nid_postfix(x509, nullptr) == 0, "X509_set_issuer_name rejects null name");
    Expect(X509_set_issuer_name_nid_postfix(x509, &fakeIssuer) == 1, "X509_set_issuer_name succeeds");

    auto* cert = reinterpret_cast<LibreSsl3Certificate*>(x509);
    Expect(cert->certInfo->issuer == &fakeIssuer, "X509_set_issuer_name stores issuer pointer");
    Expect(x509->certInfo->encModified == 1, "X509_set_issuer_name invalidates cached encoding");

    const_cast<LibreSsl3CertificateInfo*>(cert->certInfo)->issuer = nullptr;
    FreeCertificate_nid_no_patch(x509);
    Expect(allocations.empty(), "TestX509SetIssuerName frees all allocations");
}

void TestX509SetPubkey() {
    LibreSsl3X509* x509 = X509_new_nid_postfix();
    Expect(x509 != nullptr, "X509_new for pubkey test");

    LibreSsl3EvpPkey* firstKey = MakeEcPkey();
    LibreSsl3EvpPkey* secondKey = MakeEcPkey();

    Expect(X509_set_pubkey_nid_postfix(nullptr, firstKey) == 0, "X509_set_pubkey rejects null x509");
    Expect(X509_set_pubkey_nid_postfix(x509, nullptr) == 0, "X509_set_pubkey rejects null pkey");

    x509->certInfo->encModified = 0;
    Expect(X509_set_pubkey_nid_postfix(x509, firstKey) == 1, "X509_set_pubkey succeeds with first EC key");
    Expect(x509->certInfo->encModified == 1, "X509_set_pubkey invalidates cached encoding");

    auto* cert = reinterpret_cast<LibreSsl3Certificate*>(x509);
    LibreSsl3X509Pubkey* pub = X509_get_X509_PUBKEY_nid_postfix(cert);
    Expect(pub != nullptr && pub->algor != nullptr && pub->publicKey != nullptr, "X509_set_pubkey populates algor and publicKey");
    Expect(X509_get0_pubkey_nid_postfix(cert) == firstKey, "X509_get0_pubkey returns first key");

    void* algOid = nullptr;
    const unsigned char* firstBytes = nullptr;
    int firstLen = 0;
    void* algor = nullptr;
    Expect(X509_PUBKEY_get0_param_nid_postfix(&algOid, &firstBytes, &firstLen, &algor, pub) == 1, "X509_PUBKEY_get0_param succeeds on first key");
    Expect(algOid != nullptr && algor != nullptr && firstBytes != nullptr && firstLen > 0, "X509_PUBKEY_get0_param returns populated fields");
    std::vector<unsigned char> savedFirst(firstBytes, firstBytes + firstLen);

    x509->certInfo->encModified = 0;
    Expect(X509_set_pubkey_nid_postfix(x509, secondKey) == 1, "X509_set_pubkey replaces with second EC key");
    Expect(x509->certInfo->encModified == 1, "X509_set_pubkey invalidates cached encoding on replacement");
    Expect(X509_get0_pubkey_nid_postfix(cert) == secondKey, "X509_get0_pubkey returns second key");

    LibreSsl3X509Pubkey* pub2 = X509_get_X509_PUBKEY_nid_postfix(cert);
    const unsigned char* secondBytes = nullptr;
    int secondLen = 0;
    Expect(X509_PUBKEY_get0_param_nid_postfix(nullptr, &secondBytes, &secondLen, nullptr, pub2) == 1, "X509_PUBKEY_get0_param succeeds on second key");
    Expect(secondLen == firstLen && std::memcmp(savedFirst.data(), secondBytes, static_cast<std::size_t>(secondLen)) != 0, "X509_set_pubkey updates public key bytes");

    EVP_PKEY_free_nid_disambig1_nid_postfix(firstKey);
    EVP_PKEY_free_nid_disambig1_nid_postfix(secondKey);
    FreeCertificate_nid_no_patch(x509);
    Expect(allocations.empty(), "TestX509SetPubkey frees all allocations");
}

}

int main() {
    std::array<void*, 10> api{
        reinterpret_cast<void*>(Allocate_nid_no_patch),
        reinterpret_cast<void*>(Free_nid_no_patch),
        reinterpret_cast<void*>(Calloc_nid_no_patch),
        reinterpret_cast<void*>(Reallocate_nid_no_patch),
        reinterpret_cast<void*>(Align_nid_no_patch),
        reinterpret_cast<void*>(Realign_nid_no_patch),
        reinterpret_cast<void*>(PosixAlign_nid_no_patch),
    };
    ApplicationHeapRegister_nid_no_patch(api.data());
    TestX509New();
    TestX509SetIssuerName();
    TestX509SetPubkey();
    std::puts("guest_libressl3_x509_create passed");
    return 0;
}
