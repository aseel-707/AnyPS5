#include "prx/libSceLibreSsl3/include/Api.hpp"
#include "prx/libSceLibreSsl3/include/X509.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libc/include/Api.hpp"
#include <cerrno>
#include <cstdint>
#include <span>
#include <vector>

namespace {

class PreservedErrno {
public:
    PreservedErrno() : saved(errno) {}
    ~PreservedErrno() { errno = saved; }
private:
    int saved;
};

void MarkEncodingModified(LibreSsl3CertificateInfo* certInfo, const char* function, const char* file, int line) {
    auto* info = reinterpret_cast<LibreSsl3X509CertInfo*>(certInfo);
    if (!GuestWritable_nid_no_patch(&info->encModified, sizeof(info->encModified)))
        NotImplementedAt_nid_no_patch(function, file, line);
    const std::int32_t modified = 1;
    if (!GuestCopyOut_nid_no_patch(&info->encModified, &modified, sizeof(modified)))
        NotImplementedAt_nid_no_patch(function, file, line);
}

}

extern "C" {

LibreSsl3X509* APS5_VABI X509_new_nid_postfix(void) {
    PreservedErrno guard;
    auto* cert = static_cast<LibreSsl3Certificate*>(
        calloc_nid_postfix(1, sizeof(LibreSsl3Certificate)));
    if (!cert) return nullptr;

    auto* certInfo = static_cast<LibreSsl3CertificateInfo*>(
        calloc_nid_postfix(1, sizeof(LibreSsl3CertificateInfo)));
    if (!certInfo) {
        free_nid_postfix(cert);
        return nullptr;
    }

    reinterpret_cast<LibreSsl3X509CertInfo*>(certInfo)->encModified = 1;
    cert->certInfo = certInfo;
    cert->sigAlg = nullptr;
    auto* x509 = reinterpret_cast<LibreSsl3X509*>(cert);
    x509->references = 1;
    return x509;
}

int APS5_VABI X509_set_issuer_name_nid_postfix(LibreSsl3X509* x, void* name) {
    if (!x || !name) return 0;

    PreservedErrno guard;
    auto* cert = reinterpret_cast<LibreSsl3Certificate*>(x);
    LibreSsl3CertificateInfo* certInfo = nullptr;

    if (!GuestCopyIn_nid_no_patch(&certInfo, &cert->certInfo, sizeof(certInfo)))
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);

    if (!certInfo) return 0;

    if (!GuestWritable_nid_no_patch(&certInfo->issuer, sizeof(certInfo->issuer)))
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);

    if (!GuestCopyOut_nid_no_patch(&certInfo->issuer, &name, sizeof(name)))
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);

    MarkEncodingModified(certInfo, __func__, __FILE__, __LINE__);
    return 1;
}

int APS5_VABI X509_set_pubkey_nid_postfix(LibreSsl3X509* x, LibreSsl3EvpPkey* pkey) {
    if (!x || !pkey) return 0;

    PreservedErrno guard;
    auto* cert = reinterpret_cast<LibreSsl3Certificate*>(x);
    LibreSsl3CertificateInfo* certInfo = nullptr;

    if (!GuestCopyIn_nid_no_patch(&certInfo, &cert->certInfo, sizeof(certInfo)))
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);

    if (!certInfo) return 0;

    const int derLength = i2d_PUBKEY_nid_postfix(pkey, nullptr);
    if (derLength <= 0) return 0;

    std::vector<unsigned char> der(static_cast<std::size_t>(derLength));
    unsigned char* out = der.data();
    if (i2d_PUBKEY_nid_postfix(pkey, &out) != derLength) return 0;

    std::span<const unsigned char> input(der.data(), der.size());
    LibreSsl3X509Pubkey* decoded = LibreSsl3DecodeX509Pubkey_nid_no_patch(input);
    if (!decoded || !input.empty()) {
        LibreSsl3FreeX509Pubkey_nid_no_patch(decoded);
        return 0;
    }

    if (EVP_PKEY_up_ref_nid_postfix(pkey) != 1) {
        LibreSsl3FreeX509Pubkey_nid_no_patch(decoded);
        return 0;
    }
    decoded->pkey = pkey;

    LibreSsl3X509Pubkey* previousKey = nullptr;
    if (!GuestCopyIn_nid_no_patch(&previousKey, &certInfo->key, sizeof(previousKey))) {
        LibreSsl3FreeX509Pubkey_nid_no_patch(decoded);
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);
    }

    if (!GuestWritable_nid_no_patch(&certInfo->key, sizeof(certInfo->key))) {
        LibreSsl3FreeX509Pubkey_nid_no_patch(decoded);
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);
    }

    if (!GuestCopyOut_nid_no_patch(&certInfo->key, &decoded, sizeof(decoded))) {
        LibreSsl3FreeX509Pubkey_nid_no_patch(decoded);
        NotImplementedAt_nid_no_patch(__func__, __FILE__, __LINE__);
    }

    MarkEncodingModified(certInfo, __func__, __FILE__, __LINE__);
    if (previousKey) LibreSsl3FreeX509Pubkey_nid_no_patch(previousKey);
    return 1;
}

}
