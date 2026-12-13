#include "prx/libSceLibreSsl3/libSceLibreSsl3.hpp"
#include "prx/libSceLibreSsl3/include/PkeyMethod.hpp"
#include "prx/libSceLibreSsl/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/libc.hpp"

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {

constexpr int NidPrime256v1 = 415;
constexpr int NidSecp384r1 = 715;
constexpr int RsaType = 6;
constexpr int EcType = 408;

void Require(bool condition, int line = __builtin_LINE()) {
    if (!condition) {
        std::fprintf(stderr, "Slice1Exports test failed at line %d\n", line);
        std::abort();
    }
}

void* ReserveInaccessiblePage() {
#if defined(_WIN32)
    void* page = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_NOACCESS);
    Require(page != nullptr);
    return page;
#else
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(pageSize > 0);
    void* page = mmap(nullptr, static_cast<std::size_t>(pageSize), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Require(page != MAP_FAILED);
    return page;
#endif
}

void ReleaseInaccessiblePage(void* page) {
#if defined(_WIN32)
    Require(VirtualFree(page, 0, MEM_RELEASE) != 0);
#else
    const long pageSize = sysconf(_SC_PAGESIZE);
    Require(munmap(page, static_cast<std::size_t>(pageSize)) == 0);
#endif
}

template<typename TAction>
void ExpectThrowsPreservingErrno(TAction action, int line = __builtin_LINE()) {
    errno = ENOENT;
    bool threw = false;
    try {
        action();
    } catch (const std::exception&) {
        threw = true;
    }
    Require(threw, line);
    Require(errno == ENOENT, line);
}

Bignum* MakeBignum(std::uint64_t value) {
    unsigned char bytes[8]{};
    for (int i = 0; i < 8; ++i) bytes[7 - i] = static_cast<unsigned char>((value >> (i * 8)) & 0xff);
    return BN_bin2bn_nid_postfix(bytes, 8, nullptr);
}

std::vector<unsigned char> BignumBytes(const Bignum* number) {
    const int length = (BN_num_bits_nid_postfix(number) + 7) / 8;
    std::vector<unsigned char> bytes(static_cast<std::size_t>(length));
    if (length > 0) Require(BN_bn2bin_nid_postfix(number, bytes.data()) == length);
    return bytes;
}

void TestOpenSslInitSsl() {
    bool threwNotImplemented = false;
    try {
        (void)OPENSSL_init_ssl_nid_postfix(0x2, nullptr);
    } catch (const std::runtime_error& error) {
        threwNotImplemented = std::strstr(error.what(), "not implemented") != nullptr;
    }
    Require(threwNotImplemented);
    Require(OPENSSL_init_ssl_nid_postfix(0x1, nullptr) == 1);
    Require(OPENSSL_init_ssl_nid_postfix(0x2, nullptr) == 1);
    Require(OPENSSL_init_ssl_nid_postfix(0x0, nullptr) == 1);
}

void TestRsaPublicKeyDupAndCheckKey(void* inaccessible) {
    Require(RSAPublicKey_dup_nid_postfix(nullptr) == nullptr);
    ExpectThrowsPreservingErrno([&] {
        (void)RSAPublicKey_dup_nid_postfix(static_cast<const LibreSsl3Rsa*>(inaccessible));
    });

    LibreSsl3Rsa* empty = RSA_new_nid_disambig1_nid_postfix();
    Require(empty != nullptr);
    Require(RSAPublicKey_dup_nid_postfix(empty) == nullptr);
    RSA_free_nid_disambig1_nid_postfix(empty);

    LibreSsl3Rsa* rsa = RSA_new_nid_disambig1_nid_postfix();
    Require(rsa != nullptr);
    Bignum* p = MakeBignum(61);
    Bignum* q = MakeBignum(53);
    Bignum* n = MakeBignum(3233);
    Bignum* e = MakeBignum(17);
    Bignum* d = MakeBignum(2753);
    Bignum* dmp1 = MakeBignum(53);
    Bignum* dmq1 = MakeBignum(49);
    Bignum* iqmp = MakeBignum(38);
    Require(p && q && n && e && d && dmp1 && dmq1 && iqmp);
    Require(RSA_set0_key_nid_postfix(rsa, reinterpret_cast<LibreSsl3Bignum*>(n),
        reinterpret_cast<LibreSsl3Bignum*>(e), reinterpret_cast<LibreSsl3Bignum*>(d)) == 1);
    Require(RSA_set0_factors_nid_postfix(rsa, reinterpret_cast<LibreSsl3Bignum*>(p),
        reinterpret_cast<LibreSsl3Bignum*>(q)) == 1);
    Require(RSA_set0_crt_params_nid_postfix(rsa, reinterpret_cast<LibreSsl3Bignum*>(dmp1),
        reinterpret_cast<LibreSsl3Bignum*>(dmq1), reinterpret_cast<LibreSsl3Bignum*>(iqmp)) == 1);
    Require(RSA_check_key_nid_postfix(rsa) == 1);

    LibreSsl3Rsa* dup = RSAPublicKey_dup_nid_postfix(rsa);
    Require(dup != nullptr);
    Require(dup != rsa);
    const void* dupN = nullptr;
    const void* dupE = nullptr;
    const void* dupD = nullptr;
    RSA_get0_key_nid_postfix(dup, &dupN, &dupE, &dupD);
    Require(dupN != nullptr && dupE != nullptr && dupD == nullptr);
    Require(dupN != rsa->n && dupE != rsa->e);
    const void* dupP = nullptr;
    const void* dupQ = nullptr;
    RSA_get0_factors_nid_postfix(dup, &dupP, &dupQ);
    Require(dupP == nullptr && dupQ == nullptr);
    const void* dupDmp1 = nullptr;
    const void* dupDmq1 = nullptr;
    const void* dupIqmp = nullptr;
    RSA_get0_crt_params_nid_postfix(dup, &dupDmp1, &dupDmq1, &dupIqmp);
    Require(dupDmp1 == nullptr && dupDmq1 == nullptr && dupIqmp == nullptr);
    Require(BignumBytes(static_cast<const Bignum*>(dupN)) == BignumBytes(static_cast<const Bignum*>(rsa->n)));
    Require(BignumBytes(static_cast<const Bignum*>(dupE)) == BignumBytes(static_cast<const Bignum*>(rsa->e)));

    static_cast<LibreSsl3Bignum*>(rsa->p)->negative = 1;
    ExpectThrowsPreservingErrno([&] { (void)RSA_check_key_nid_postfix(rsa); });
    static_cast<LibreSsl3Bignum*>(rsa->p)->negative = 0;

    RSA_free_nid_disambig1_nid_postfix(rsa);
    Require(BN_num_bits_nid_postfix(static_cast<const Bignum*>(dupN)) == 12);
    Require(BN_num_bits_nid_postfix(static_cast<const Bignum*>(dupE)) == 5);
    RSA_free_nid_disambig1_nid_postfix(dup);
}

void TestEcdsaDoSignAndVerify(void* inaccessible) {
    for (const int curveNid : {NidPrime256v1, NidSecp384r1}) {
        EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(curveNid);
        Require(ec != nullptr);
        Require(EC_KEY_generate_key_nid_postfix(ec) == 1);

        std::array<unsigned char, 32> digest{};
        for (std::size_t i = 0; i < digest.size(); ++i) digest[i] = static_cast<unsigned char>(i + 1);

        LibreSsl3EcdsaSig* sig = ECDSA_do_sign_nid_postfix(digest.data(), static_cast<int>(digest.size()), ec);
        Require(sig != nullptr);
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), sig, ec) == 1);

        digest[0] ^= 0x5a;
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), sig, ec) == 0);
        digest[0] ^= 0x5a;

        const void* rPtr = nullptr;
        const void* sPtr = nullptr;
        ECDSA_SIG_get0_nid_postfix(sig, &rPtr, &sPtr);
        Require(rPtr != nullptr && sPtr != nullptr);

        LibreSsl3EcdsaSig nullField{nullptr, const_cast<void*>(sPtr)};
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), &nullField, ec) == 0);

        Bignum* zero = BN_new_nid_postfix();
        Require(zero != nullptr);
        LibreSsl3EcdsaSig zeroSig{zero, const_cast<void*>(sPtr)};
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), &zeroSig, ec) == 0);

        Bignum* neg = MakeBignum(7);
        Require(neg != nullptr);
        neg->neg = 1;
        LibreSsl3EcdsaSig negSig{neg, const_cast<void*>(sPtr)};
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), &negSig, ec) == 0);
        BN_free_nid_postfix(zero);
        BN_free_nid_postfix(neg);

        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), nullptr, ec) == -1);
        Require(ERR_get_error_nid_postfix() != 0);
        Require(ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), sig, nullptr) == -1);
        Require(ERR_get_error_nid_postfix() != 0);
        Require(ECDSA_do_verify_nid_postfix(digest.data(), -1, sig, ec) == -1);
        Require(ECDSA_do_verify_nid_postfix(nullptr, 32, sig, ec) == -1);

        ExpectThrowsPreservingErrno([&] {
            (void)ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()),
                static_cast<const LibreSsl3EcdsaSig*>(inaccessible), ec);
        });
        ExpectThrowsPreservingErrno([&] {
            (void)ECDSA_do_verify_nid_postfix(static_cast<const unsigned char*>(inaccessible), 32, sig, ec);
        });
        LibreSsl3EcdsaSig badR{inaccessible, const_cast<void*>(sPtr)};
        ExpectThrowsPreservingErrno([&] {
            (void)ECDSA_do_verify_nid_postfix(digest.data(), static_cast<int>(digest.size()), &badR, ec);
        });

        ECDSA_SIG_free_nid_postfix(sig);
        EC_KEY_free_nid_postfix(ec);
    }
}

void TestEcPointAffineFaults(void* inaccessible) {
    EcGroup* group = EC_GROUP_new_by_curve_name_nid_postfix(NidPrime256v1);
    Require(group != nullptr);
    EcPoint* point = EC_POINT_new_nid_postfix(group);
    Require(point != nullptr);
    ExpectThrowsPreservingErrno([&] {
        (void)EC_POINT_get_affine_coordinates_GFp_nid_postfix(static_cast<const EcGroup*>(inaccessible), point, nullptr, nullptr, nullptr);
    });
    ExpectThrowsPreservingErrno([&] {
        (void)EC_POINT_set_affine_coordinates_GFp_nid_postfix(group, static_cast<EcPoint*>(inaccessible), nullptr, nullptr, nullptr);
    });
    Bignum* badX = MakeBignum(1);
    Bignum* badY = MakeBignum(2);
    Require(EC_POINT_set_affine_coordinates_GFp_nid_postfix(group, point,
        reinterpret_cast<const LibreSsl3Bignum*>(badX), reinterpret_cast<const LibreSsl3Bignum*>(badY), nullptr) == 0);
    BN_free_nid_postfix(badX);
    BN_free_nid_postfix(badY);
    EC_POINT_free_nid_postfix(point);
    EC_GROUP_free_nid_postfix(group);
}

void TestEvpPkeyAndDigestSignVerifyAndPem() {
    EcKey* ec1 = EC_KEY_new_by_curve_name_nid_postfix(NidPrime256v1);
    EcKey* ec2 = EC_KEY_new_by_curve_name_nid_postfix(NidPrime256v1);
    Require(ec1 != nullptr && ec2 != nullptr);
    Require(EC_KEY_generate_key_nid_postfix(ec1) == 1);
    Require(EC_KEY_generate_key_nid_postfix(ec2) == 1);

    LibreSsl3EvpPkey* pkey = EVP_PKEY_new_nid_disambig1_nid_postfix();
    Require(pkey != nullptr);
    Require(EVP_PKEY_set1_EC_KEY_nid_postfix(pkey, reinterpret_cast<LibreSsl3EcKey*>(ec1)) == 1);
    Require(EVP_PKEY_set1_EC_KEY_nid_postfix(pkey, reinterpret_cast<LibreSsl3EcKey*>(ec2)) == 1);

    LibreSsl3EvpPkey* dest = EVP_PKEY_new_nid_disambig1_nid_postfix();
    EcKey* emptyEc = EC_KEY_new_nid_postfix();
    Require(dest != nullptr && emptyEc != nullptr);
    Require(EVP_PKEY_assign_nid_postfix(dest, EcType, emptyEc) == 1);
    Require(EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(dest, pkey) == 1);

    LibreSsl3EvpPkey nonEcTo{};
    nonEcTo.type = 1034;
    LibreSsl3EvpPkey nonEcFrom{};
    nonEcFrom.type = 1034;
    Require(EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(&nonEcTo, &nonEcFrom) == 0);

    LibreSsl3Pkcs8PrivKeyInfo* p8 = EVP_PKEY2PKCS8_nid_postfix(pkey);
    Require(p8 != nullptr);
    LibreSsl3EvpPkey* fromP8 = EVP_PKCS82PKEY_nid_postfix(p8);
    Require(fromP8 != nullptr);
    PKCS8_PRIV_KEY_INFO_free_nid_postfix(p8);

    LibreSsl3PkeyContext* ecCtx = EVP_PKEY_CTX_new_id_nid_postfix(EcType, nullptr);
    Require(ecCtx != nullptr);
    EVP_PKEY_CTX_free_nid_postfix(ecCtx);

    const auto* sha256 = reinterpret_cast<const LibreSsl3::DigestMethod*>(EVP_sha256_nid_postfix());
    const unsigned char message[] = "slice1-digest-sign-verify";
    LibreSsl3EvpPkey* hmacKey = EVP_PKEY_new_mac_key_nid_postfix(855, nullptr,
        reinterpret_cast<const unsigned char*>("slice1-hmac-secret"), 18);
    Require(hmacKey != nullptr);
    LibreSsl3::DigestContext* signCtx = EVP_MD_CTX_new_nid_postfix();
    Require(signCtx != nullptr);
    Require(EVP_DigestSignInit_nid_postfix(signCtx, nullptr, sha256, nullptr, hmacKey) == 1);
    Require(signCtx->update(signCtx, message, sizeof(message) - 1) == 1);
    std::size_t sigLen = 0;
    Require(EVP_DigestSignFinal_nid_postfix(signCtx, nullptr, &sigLen) == 1);
    Require(sigLen == 32);
    std::vector<unsigned char> mac(sigLen);
    Require(EVP_DigestSignFinal_nid_postfix(signCtx, mac.data(), &sigLen) == 1);
    Require(sigLen == 32);
    EVP_MD_CTX_free_nid_postfix(signCtx);
    EVP_PKEY_free_nid_disambig1_nid_postfix(hmacKey);

    unsigned char digest[32]{};
    SHA256_nid_postfix(message, sizeof(message) - 1, digest);
    std::vector<unsigned char> ecSig(static_cast<std::size_t>(ECDSA_size_nid_postfix(ec2)));
    unsigned int ecSigLen = 0;
    Require(ECDSA_sign_nid_postfix(0, digest, sizeof(digest), ecSig.data(), &ecSigLen, ec2) == 1);
    ecSig.resize(ecSigLen);

    LibreSsl3::DigestContext* verifyCtx = EVP_MD_CTX_new_nid_postfix();
    Require(verifyCtx != nullptr);
    Require(EVP_DigestVerifyInit_nid_disambig1_nid_postfix(verifyCtx, nullptr, sha256, nullptr, fromP8) == 1);
    Require(verifyCtx->update(verifyCtx, message, sizeof(message) - 1) == 1);
    Require(EVP_DigestVerifyFinal_nid_disambig1_nid_postfix(verifyCtx, ecSig.data(), ecSig.size()) == 1);
    EVP_MD_CTX_free_nid_postfix(verifyCtx);

    LibreSsl::Bio* bio = BIO_new_nid_postfix(BIO_s_mem_nid_postfix());
    Require(bio != nullptr);
    Require(PEM_write_bio_PrivateKey_nid_postfix(bio, pkey, nullptr, nullptr, 0, nullptr, nullptr) == 1);
    LibreSsl3EvpPkey* pemRead = PEM_read_bio_PrivateKey_nid_disambig1_nid_postfix(bio, nullptr, nullptr, nullptr);
    Require(pemRead != nullptr);
    Require(EVP_PKEY_id_nid_disambig1_nid_postfix(pemRead) == EcType);
    BIO_free_nid_postfix(bio);
    EVP_PKEY_free_nid_disambig1_nid_postfix(pemRead);

    EVP_PKEY_free_nid_disambig1_nid_postfix(fromP8);
    EVP_PKEY_free_nid_disambig1_nid_postfix(dest);
    EVP_PKEY_free_nid_disambig1_nid_postfix(pkey);
    EC_KEY_free_nid_postfix(ec1);
    EC_KEY_free_nid_postfix(ec2);
}

int gForeignParamCopyCalls = 0;

int APS5_VABI ForeignParamCopy(LibreSsl3EvpPkey*, const LibreSsl3EvpPkey*) {
    ++gForeignParamCopyCalls;
    return 1;
}

template<typename TAction>
void ExpectGuestFaultPreservingErrno(TAction action, int line = __builtin_LINE()) {
    errno = ENOENT;
    bool faulted = false;
    try {
        action();
    } catch (const std::runtime_error& error) {
        faulted = std::string_view(error.what()).find("faults on") != std::string_view::npos;
    }
    Require(faulted, line);
    Require(errno == ENOENT, line);
}

template<typename TAction>
void ExpectNotImplemented(TAction action, int line = __builtin_LINE()) {
    bool threwNotImplemented = false;
    try {
        action();
    } catch (const std::runtime_error& error) {
        threwNotImplemented = std::string_view(error.what()).find("not implemented") != std::string_view::npos;
    }
    Require(threwNotImplemented, line);
}

void TestEcdsaDoVerifyBoundedDigest(void* inaccessible) {
    EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(NidPrime256v1);
    Require(ec != nullptr);
    Require(EC_KEY_generate_key_nid_postfix(ec) == 1);

    std::array<unsigned char, 32> digest{};
    for (std::size_t i = 0; i < digest.size(); ++i) digest[i] = static_cast<unsigned char>(0xa0 + i);
    LibreSsl3EcdsaSig* sig = ECDSA_do_sign_nid_postfix(digest.data(), static_cast<int>(digest.size()), ec);
    Require(sig != nullptr);

    ExpectGuestFaultPreservingErrno([&] {
        (void)ECDSA_do_verify_nid_postfix(static_cast<const unsigned char*>(inaccessible),
            std::numeric_limits<int>::max(), sig, ec);
    });

#if defined(_WIN32)
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const std::size_t pageSize = info.dwPageSize;
    auto* pages = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, pageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Require(pages != nullptr);
    DWORD oldProtect = 0;
    Require(VirtualProtect(pages + pageSize, pageSize, PAGE_NOACCESS, &oldProtect) != 0);
#else
    const long rawPage = sysconf(_SC_PAGESIZE);
    Require(rawPage > 0);
    const std::size_t pageSize = static_cast<std::size_t>(rawPage);
    auto* pages = static_cast<unsigned char*>(
        mmap(nullptr, pageSize * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    Require(pages != MAP_FAILED);
    Require(mprotect(pages + pageSize, pageSize, PROT_NONE) == 0);
#endif
    unsigned char* const tailDigest = pages + pageSize - digest.size();
    std::memcpy(tailDigest, digest.data(), digest.size());
    Require(ECDSA_do_verify_nid_postfix(tailDigest, std::numeric_limits<int>::max(), sig, ec) == 1);
#if defined(_WIN32)
    Require(VirtualFree(pages, 0, MEM_RELEASE) != 0);
#else
    Require(munmap(pages, pageSize * 2) == 0);
#endif

    ECDSA_SIG_free_nid_postfix(sig);
    EC_KEY_free_nid_postfix(ec);
}

void TestCopyParametersForeignMethodRejection() {
    gForeignParamCopyCalls = 0;
    LibreSsl3PkeyAsn1Method foreignMethod{};
    foreignMethod.keyType = 950;
    foreignMethod.parameterCopy = reinterpret_cast<void*>(&ForeignParamCopy);

    LibreSsl3EvpPkey foreignFrom{};
    foreignFrom.type = 950;
    foreignFrom.method = &foreignMethod;
    LibreSsl3EvpPkey foreignTo{};
    foreignTo.type = 950;
    foreignTo.method = &foreignMethod;

    ExpectNotImplemented([&] {
        (void)EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(&foreignTo, &foreignFrom);
    });
    Require(gForeignParamCopyCalls == 0);

    LibreSsl3EvpPkey bareTo{};
    bareTo.type = 950;
    ExpectNotImplemented([&] {
        (void)EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(&bareTo, &foreignFrom);
    });
    Require(gForeignParamCopyCalls == 0);

    LibreSsl3EvpPkey* hmacFrom = EVP_PKEY_new_mac_key_nid_postfix(855, nullptr,
        reinterpret_cast<const unsigned char*>("secret"), 6);
    Require(hmacFrom != nullptr);
    LibreSsl3EvpPkey foreignHmacTo{};
    foreignHmacTo.type = 855;
    foreignHmacTo.method = &foreignMethod;
    ExpectNotImplemented([&] {
        (void)EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(&foreignHmacTo, hmacFrom);
    });
    Require(gForeignParamCopyCalls == 0);

    LibreSsl3EvpPkey bareHmacTo{};
    bareHmacTo.type = 855;
    Require(EVP_PKEY_copy_parameters_nid_disambig1_nid_postfix(&bareHmacTo, hmacFrom) == 0);
    Require(ERR_get_error_nid_postfix() != 0);
    EVP_PKEY_free_nid_disambig1_nid_postfix(hmacFrom);
}

void TestPkeyCtxCrossTypeRebind() {
    while (ERR_get_error_nid_postfix() != 0) {}

    EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(NidPrime256v1);
    Require(ec != nullptr);
    Require(EC_KEY_generate_key_nid_postfix(ec) == 1);

    std::array<unsigned char, 32> digest{};
    for (std::size_t i = 0; i < digest.size(); ++i) digest[i] = static_cast<unsigned char>(0x30 + i);
    std::vector<unsigned char> ecSig(static_cast<std::size_t>(ECDSA_size_nid_postfix(ec)));
    unsigned int ecSigLen = 0;
    Require(ECDSA_sign_nid_postfix(0, digest.data(), static_cast<int>(digest.size()), ecSig.data(), &ecSigLen, ec) == 1);
    ecSig.resize(ecSigLen);

    LibreSsl3EvpPkey* pkey = EVP_PKEY_new_nid_disambig1_nid_postfix();
    Require(pkey != nullptr);
    Require(EVP_PKEY_set1_EC_KEY_nid_postfix(pkey, reinterpret_cast<LibreSsl3EcKey*>(ec)) == 1);

    LibreSsl3PkeyContext* ecCtx = EVP_PKEY_CTX_new_nid_postfix(pkey, nullptr);
    Require(ecCtx != nullptr);
    Require(EVP_PKEY_verify_init_nid_postfix(ecCtx) == 1);
    Require(EVP_PKEY_verify_nid_postfix(ecCtx, ecSig.data(), ecSig.size(), digest.data(), digest.size()) == 1);

    LibreSsl3Rsa* rsa = RSA_new_nid_disambig1_nid_postfix();
    Require(rsa != nullptr);
    Require(EVP_PKEY_assign_nid_postfix(pkey, RsaType, rsa) == 1);

    Require(EVP_PKEY_verify_nid_postfix(ecCtx, ecSig.data(), ecSig.size(), digest.data(), digest.size()) == -1);
    Require(ERR_get_error_nid_postfix() != 0);
    Require(EVP_PKEY_derive_init_nid_postfix(ecCtx) == -1);
    Require(ERR_get_error_nid_postfix() != 0);
    EVP_PKEY_CTX_free_nid_postfix(ecCtx);
    EVP_PKEY_free_nid_disambig1_nid_postfix(pkey);

    LibreSsl3Rsa* rsa2 = RSA_new_nid_disambig1_nid_postfix();
    Require(rsa2 != nullptr);
    LibreSsl3EvpPkey* rsaPkey = EVP_PKEY_new_nid_disambig1_nid_postfix();
    Require(rsaPkey != nullptr);
    Require(EVP_PKEY_set1_RSA_nid_disambig1_nid_postfix(rsaPkey, rsa2) == 1);

    LibreSsl3PkeyContext* rsaCtx = EVP_PKEY_CTX_new_nid_postfix(rsaPkey, nullptr);
    Require(rsaCtx != nullptr);
    Require(EVP_PKEY_sign_init_nid_postfix(rsaCtx) == 1);
    Require(EVP_PKEY_set1_EC_KEY_nid_postfix(rsaPkey, reinterpret_cast<LibreSsl3EcKey*>(ec)) == 1);

    std::size_t outLen = 0;
    Require(EVP_PKEY_sign_nid_postfix(rsaCtx, nullptr, &outLen, digest.data(), digest.size()) == -1);
    Require(ERR_get_error_nid_postfix() != 0);
    EVP_PKEY_CTX_free_nid_postfix(rsaCtx);
    EVP_PKEY_free_nid_disambig1_nid_postfix(rsaPkey);
    RSA_free_nid_disambig1_nid_postfix(rsa2);
    EC_KEY_free_nid_postfix(ec);
}

class GuardedPage {
public:
    GuardedPage() {
#if defined(_WIN32)
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        bytes = info.dwPageSize;
        data = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        Require(data != nullptr);
#else
        const long page = sysconf(_SC_PAGESIZE);
        Require(page > 0);
        bytes = static_cast<std::size_t>(page);
        data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        Require(data != nullptr && data != MAP_FAILED);
#endif
    }

    ~GuardedPage() {
#if defined(_WIN32)
        VirtualFree(data, 0, MEM_RELEASE);
#else
        munmap(data, bytes);
#endif
    }

    template <typename T>
    T* Store(const T& value) {
        Require(sizeof(value) <= bytes);
        std::memcpy(data, &value, sizeof(value));
        return static_cast<T*>(data);
    }

    void SetReadOnly() {
#if defined(_WIN32)
        DWORD previous = 0;
        Require(VirtualProtect(data, bytes, PAGE_READONLY, &previous) != 0);
#else
        Require(mprotect(data, bytes, PROT_READ) == 0);
#endif
    }

    void SetReadWrite() {
#if defined(_WIN32)
        DWORD previous = 0;
        Require(VirtualProtect(data, bytes, PAGE_READWRITE, &previous) != 0);
#else
        Require(mprotect(data, bytes, PROT_READ | PROT_WRITE) == 0);
#endif
    }

private:
    void* data = nullptr;
    std::size_t bytes = 0;
};

template <typename TAction>
void ExpectInvalidArgPreservingErrno(TAction action, int line = __builtin_LINE()) {
    errno = ENOENT;
    bool threw = false;
    try {
        action();
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Require(threw, line);
    Require(errno == ENOENT, line);
}

void TestReadOnlyOldKeyPreservesPkeyOnReplace() {
    GuardedPage rsaPage;
    LibreSsl3Rsa initialRsa{};
    initialRsa.references = 2;
    LibreSsl3Rsa* roRsa = rsaPage.Store(initialRsa);

    LibreSsl3EcKey replacementEc{};
    replacementEc.references = 2;
    LibreSsl3Rsa replacementRsa{};
    replacementRsa.references = 2;

    LibreSsl3EvpPkey bareRsaPkey{};
    bareRsaPkey.references = 1;
    bareRsaPkey.type = RsaType;
    bareRsaPkey.key = roRsa;

    rsaPage.SetReadOnly();
    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_assign_nid_postfix(&bareRsaPkey, EcType, &replacementEc);
    });
    Require(bareRsaPkey.type == RsaType);
    Require(bareRsaPkey.method == nullptr);
    Require(bareRsaPkey.key == roRsa);
    Require(roRsa->references == 2);

    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_set1_EC_KEY_nid_postfix(&bareRsaPkey, &replacementEc);
    });
    Require(bareRsaPkey.type == RsaType);
    Require(bareRsaPkey.method == nullptr);
    Require(bareRsaPkey.key == roRsa);
    Require(roRsa->references == 2);
    Require(replacementEc.references == 2);

    rsaPage.SetReadWrite();
    Require(EVP_PKEY_set1_EC_KEY_nid_postfix(&bareRsaPkey, &replacementEc) == 1);
    Require(bareRsaPkey.type == EcType);
    Require(bareRsaPkey.key == &replacementEc);
    Require(roRsa->references == 1);
    Require(replacementEc.references == 3);

    roRsa->references = 2;
    LibreSsl3EvpPkey methodRsaPkey{};
    methodRsaPkey.references = 1;
    Require(EVP_PKEY_set1_RSA_nid_disambig1_nid_postfix(&methodRsaPkey, roRsa) == 1);
    const void* const nativeRsaMethod = methodRsaPkey.method;
    Require(nativeRsaMethod != nullptr);
    Require(roRsa->references == 3);

    rsaPage.SetReadOnly();
    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_assign_nid_postfix(&methodRsaPkey, EcType, &replacementEc);
    });
    Require(methodRsaPkey.type == RsaType);
    Require(methodRsaPkey.method == nativeRsaMethod);
    Require(methodRsaPkey.key == roRsa);
    Require(roRsa->references == 3);

    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_set1_EC_KEY_nid_postfix(&methodRsaPkey, &replacementEc);
    });
    Require(methodRsaPkey.type == RsaType);
    Require(methodRsaPkey.method == nativeRsaMethod);
    Require(methodRsaPkey.key == roRsa);
    Require(roRsa->references == 3);
    Require(replacementEc.references == 3);

    rsaPage.SetReadWrite();
    Require(EVP_PKEY_assign_nid_postfix(&methodRsaPkey, EcType, &replacementEc) == 1);
    Require(methodRsaPkey.type == EcType);
    Require(methodRsaPkey.method == nullptr);
    Require(methodRsaPkey.key == &replacementEc);
    Require(roRsa->references == 2);

    GuardedPage ecPage;
    LibreSsl3EcKey initialEc{};
    initialEc.references = 2;
    LibreSsl3EcKey* roEc = ecPage.Store(initialEc);

    LibreSsl3EvpPkey bareEcPkey{};
    bareEcPkey.references = 1;
    bareEcPkey.type = EcType;
    bareEcPkey.key = roEc;

    ecPage.SetReadOnly();
    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_assign_nid_postfix(&bareEcPkey, RsaType, &replacementRsa);
    });
    Require(bareEcPkey.type == EcType);
    Require(bareEcPkey.key == roEc);
    Require(roEc->references == 2);

    ExpectInvalidArgPreservingErrno([&] {
        (void)EVP_PKEY_set1_EC_KEY_nid_postfix(&bareEcPkey, &replacementEc);
    });
    Require(bareEcPkey.type == EcType);
    Require(bareEcPkey.key == roEc);
    Require(roEc->references == 2);
    Require(replacementEc.references == 3);

    ecPage.SetReadWrite();
    Require(EVP_PKEY_assign_nid_postfix(&bareEcPkey, RsaType, &replacementRsa) == 1);
    Require(bareEcPkey.type == RsaType);
    Require(bareEcPkey.key == &replacementRsa);
    Require(roEc->references == 1);
}

void* APS5_VABI HostAlloc_nid_no_patch(std::size_t size) {
    return std::malloc(size == 0 ? 1 : size);
}

void APS5_VABI HostFree_nid_no_patch(void* ptr) {
    std::free(ptr);
}

void* APS5_VABI HostCalloc_nid_no_patch(std::size_t count, std::size_t size) {
    return std::calloc(count == 0 ? 1 : count, size == 0 ? 1 : size);
}

void* APS5_VABI HostRealloc_nid_no_patch(void* ptr, std::size_t size) {
    return std::realloc(ptr, size == 0 ? 1 : size);
}

void* APS5_VABI HostAlign_nid_no_patch(std::size_t, std::size_t size) {
    return std::malloc(size == 0 ? 1 : size);
}

void* APS5_VABI HostRealign_nid_no_patch(void* ptr, std::size_t, std::size_t size) {
    return std::realloc(ptr, size == 0 ? 1 : size);
}

int APS5_VABI HostPosixAlign_nid_no_patch(void** out, std::size_t, std::size_t size) {
    if (!out) return EINVAL;
    *out = std::malloc(size == 0 ? 1 : size);
    return *out ? 0 : ENOMEM;
}

}

int main() {
    std::array<void*, 10> heapApi{
        reinterpret_cast<void*>(HostAlloc_nid_no_patch),
        reinterpret_cast<void*>(HostFree_nid_no_patch),
        reinterpret_cast<void*>(HostCalloc_nid_no_patch),
        reinterpret_cast<void*>(HostRealloc_nid_no_patch),
        reinterpret_cast<void*>(HostAlign_nid_no_patch),
        reinterpret_cast<void*>(HostRealign_nid_no_patch),
        reinterpret_cast<void*>(HostPosixAlign_nid_no_patch),
    };
    ApplicationHeapRegister_nid_no_patch(heapApi.data());
    void* inaccessible = ReserveInaccessiblePage();
    TestOpenSslInitSsl();
    TestRsaPublicKeyDupAndCheckKey(inaccessible);
    TestEcdsaDoSignAndVerify(inaccessible);
    TestEcPointAffineFaults(inaccessible);
    TestEvpPkeyAndDigestSignVerifyAndPem();
    TestEcdsaDoVerifyBoundedDigest(inaccessible);
    TestCopyParametersForeignMethodRejection();
    TestPkeyCtxCrossTypeRebind();
    TestReadOnlyOldKeyPreservesPkeyOnReplace();
    ReleaseInaccessiblePage(inaccessible);
    return 0;
}
