#ifndef CORE_LIBS_PRX_LIBSCELIBRESSL_INCLUDE_X509INTERNAL_HPP
#define CORE_LIBS_PRX_LIBSCELIBRESSL_INCLUDE_X509INTERNAL_HPP

#include "prx/libSceLibreSsl/include/Api.hpp"
#include <cstddef>
#include <cstdint>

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
std::size_t LibreSslX509CopyDer_nid_no_patch(const LibreSslX509* certificate, unsigned char* out, std::size_t capacity);
bool LibreSslValidateX509AuxDer_nid_no_patch(const unsigned char* data, std::size_t length);

}

#endif
