# libSceLibreSsl3

## add Functional

- [RSAPublicKey_dup](../../../core/libs/prx/libSceLibreSsl3/src/RsaCrypto.cpp) duplicates `(n, e)` into a fresh `LibreSsl3Rsa` via `BN_dup` and `RSA_set0_key`, returning null if `rsa`, `n`, or `e` is null and faulting on unreadable guest memory. Exact error-queue entries on malformed keys are unverified on PS5.
- [ECDSA_do_verify](../../../core/libs/prx/libSceLibreSsl3/src/EcdsaSig.cpp) validates guest `signature`, `r`, `s`, and `digest`, rejects null/zero/negative components with `0`, DER-encodes `SEQUENCE { INTEGER r, INTEGER s }`, and delegates to `ECDSA_verify`. Exact error-queue entries for malformed inputs are unverified on PS5.
- [OPENSSL_init_ssl](../../../core/libs/prx/libSceLibreSsl3/src/InitSsl.cpp) accepts `OPENSSL_INIT_LOAD_CONFIG` before configuration is settled by marking configuration settled and returning `1`, matching LibreSSL `OPENSSL_config(NULL)` when no config file is present; loading an external OpenSSL config file is not implemented.
