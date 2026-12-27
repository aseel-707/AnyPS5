#ifndef CORE_LIBS_PRX_LIBSCELIBRESSL_INCLUDE_X509INTERNAL_HPP
#define CORE_LIBS_PRX_LIBSCELIBRESSL_INCLUDE_X509INTERNAL_HPP

#include "prx/libSceLibreSsl/include/Api.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

extern "C" {

void LibreSslX509CrlFree_nid_no_patch(LibreSslX509Crl* crl);
LibreSslX509Crl* LibreSslD2iX509Crl_nid_no_patch(const unsigned char* data, std::size_t length);
bool LibreSslX509CrlSame_nid_no_patch(const LibreSslX509Crl* first, const LibreSslX509Crl* second);
int LibreSslX509CrlCompare_nid_no_patch(const LibreSslX509Crl* first, const LibreSslX509Crl* second);
LibreSslX509Name* LibreSslX509NameDup_nid_no_patch(const LibreSslX509Name* name);
void LibreSslX509NameFree_nid_no_patch(void* name);
void LibreSslAsn1ObjectFree_nid_no_patch(LibreSslAsn1Object* object);
int LibreSslX509CheckPrivateKey_nid_no_patch(const LibreSslX509* certificate, const void* pkey);
int LibreSslPkeySet1EcKey_nid_no_patch(void* pkey, EcKey* key);
void LibreSslPkeyUpRef_nid_no_patch(void* pkey);
void LibreSslX509UpRef_nid_no_patch(LibreSslX509* certificate);
EcKey* LibreSslDecodeEcPrivateKeyDer_nid_no_patch(const unsigned char* data, std::size_t length);
int LibreSslEcKeysMatch_nid_no_patch(const EcKey* first, const EcKey* second);
int LibreSslCertSlotForPkey_nid_no_patch(const void* pkey);
int LibreSslCertSlotForX509_nid_no_patch(LibreSslX509* certificate);
int LibreSslX509StoreAddCertStatus_nid_no_patch(LibreSslX509Store* store, LibreSslX509* certificate);
int LibreSslX509StoreAddCrlStatus_nid_no_patch(LibreSslX509Store* store, void* crlPointer);
int LibreSslX509StoreAddBatch_nid_no_patch(LibreSslX509Store* store, LibreSslX509* const* certs, std::size_t certCount,
                                          void* const* crls, std::size_t crlCount);
std::size_t LibreSslX509CopyDer_nid_no_patch(const LibreSslX509* certificate, unsigned char* out, std::size_t capacity);
bool LibreSslX509IsSelfIssued_nid_no_patch(const LibreSslX509* certificate);
bool LibreSslX509SubjectHash_nid_no_patch(const LibreSslX509* certificate, std::uint32_t* outHash);
bool LibreSslX509CrlIssuerHash_nid_no_patch(const LibreSslX509Crl* crl, std::uint32_t* outHash);
std::size_t LibreSslPkeyCopyDer_nid_no_patch(const void* pkey, unsigned char* out, std::size_t capacity);
std::size_t LibreSslEcPrivateKeyCopyDer_nid_no_patch(const EcKey* key, unsigned char* out, std::size_t capacity);
bool LibreSslValidateX509AuxDer_nid_no_patch(const unsigned char* data, std::size_t length);

}

std::vector<unsigned char> LibreSslEncodePubkey_nid_no_patch(const LibreSslX509Pubkey* key);

#endif
