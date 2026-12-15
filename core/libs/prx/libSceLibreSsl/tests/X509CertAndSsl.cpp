#include "prx/libSceLibreSsl/include/Api.hpp"
#include "prx/libSceLibreSsl/include/Bio.hpp"
#include "prx/libSceLibreSsl/include/Error.hpp"
#include "prx/libSceLibreSsl/include/X509Internal.hpp"
#include "prx/libSceLibreSsl/libSceLibreSsl.hpp"
#include "prx/libc/include/Api.hpp"
#include "prx/libc/include/ApplicationHeap.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "X509CertAndSsl test failed at line %d\n", line);
        std::abort();
    }
}

#define Require(value) Check((value), __LINE__)

constexpr char CaSelfRevokedCrlPem[] = R"PEM(-----BEGIN X509 CRL-----
MIIBrzCBmAIBATANBgkqhkiG9w0BAQsFADAtMRUwEwYDVQQDDAxUZXN0IFJvb3Qg
Q0ExFDASBgNVBAoMC0FueVBTNSBUZXN0Fw0yNjEyMTUwNTQ4MzZaFw0zNjEyMTIw
NTQ4MzZaMCcwJQIUD1KWcPQM8gIgOJ6c9mKRNc70w4QXDTI2MTIxMjAxMzUxNlqg
DjAMMAoGA1UdFAQDAgEBMA0GCSqGSIb3DQEBCwUAA4IBAQCM1JEUOZ5py/mrgupF
ZeqL2MMXd4e6scQA6mhOlkbKq5KOXB6GYPjqnCF3EFmQoOw6nfWGoJLvmslzL1lU
SnskM6UqsyzJaFlIYuIBytWU+VkJFPra51yrsJ+NjNEH95h2EcFf1WhJruN3AAMC
bxBWzH7GWO2rdCLKrStWkyS+3/TMzo2Xp9Atxh54cCJWXqhAR+NjTE1hkz6hGnoI
+kNZBOEwqikWvsx8lt5puMBXzfSHn6ePxtyDWsg2vDuARhe7aWLJ1ox8uRxt8qms
olyDxKdFjr6Zjk6XAOIeOAlDgjkw+E4naTU+tudXBPABicRiuUc5GfjPdO45+ybP
sfE3
-----END X509 CRL-----
)PEM";

constexpr char ExpiredCaCrlPem[] = R"PEM(-----BEGIN X509 CRL-----
MIIBdTBfAgEBMA0GCSqGSIb3DQEBCwUAMC0xFTATBgNVBAMMDFRlc3QgUm9vdCBD
QTEUMBIGA1UECgwLQW55UFM1IFRlc3QXDTIwMDEwMTAwMDAwMFoXDTIwMDEwMjAw
MDAwMFowDQYJKoZIhvcNAQELBQADggEBAGC8WfVJ9a/fYAWm9orEyMNZqZi295Tv
m+JfLdsaWCoMz4wu61KQ2x0IWHS7ty5hnwKL4V9CqH3hsHKOGsQdG2Fk+Ytzc/R9
VKi9Hy7Dg0xmTz8YfXHKdxpIFDqIGHtGSWW3/9ZFzC8nN3IkqBleELUZrAyBQEVv
KYCcd4cUYC8/1qteZ6iomw2Ewk/Ouydatql7ZOHqVhHi9vGROOO1R8mYR3KOmr9s
yRgWaXWVCr9E1q78pCjLQW6RvhswiijfxZGAWjLvPTPE2k1fKsft9wsG6f/XvyVc
5ZS0AJjuC0I+zZReJK2Tzr+OWrkH88N9epu8DHovSYThkOUa9hD49Kw=
-----END X509 CRL-----
)PEM";

constexpr char InterCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDUzCCAjugAwIBAgIUGTqB+Qwx+/G08eXJo8+vT+o8+W4wDQYJKoZIhvcNAQEL
BQAwLTEVMBMGA1UEAwwMVGVzdCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVz
dDAeFw0yNjEyMTUwNTQ4MzdaFw0zNjEyMTIwNTQ4MzdaMDUxHTAbBgNVBAMMFFRl
c3QgSW50ZXJtZWRpYXRlIENBMRQwEgYDVQQKDAtBbnlQUzUgVGVzdDCCASIwDQYJ
KoZIhvcNAQEBBQADggEPADCCAQoCggEBAL/RSxkEYq4WoZZyO7BIenWwdWt78DW6
Z34x5Xhn+1R2xSqU6siv6sAjme4k5QyQ+YzWUEHgzlqB51EpPCAVmGi7y1E84AJM
jQUwA4Xa1V2iHDfelfvJ3upzcwGxHB2wDR+qZ4zQG5+D05pWZpz7tpjeUqEGef/u
KHtl+7drD4nZD8XA+uc8OUgxSfHFqBgk0sHwk2VRbsAqGc2TkhSRQxAlUjTQmHgR
mUPXtL67iPFXXkrwaHp8Kndg2u8xDOHbGIKmv0C4CvWZ8zC7l3kWnrj3ea4hf4+1
DwSOe4/xBYN13rF+PingQtSg/qwkZmieJEx3xSk1njAgYPCrOZoXwq8CAwEAAaNj
MGEwDwYDVR0TAQH/BAUwAwEB/zAOBgNVHQ8BAf8EBAMCAQYwHQYDVR0OBBYEFH7+
uZBFtpiIuDal2qiqVQ5ApDx9MB8GA1UdIwQYMBaAFCiCg8zw4qfV+GMrV/tSgfJi
ONpjMA0GCSqGSIb3DQEBCwUAA4IBAQBj7ebBs68uRWzUE3srPYl3yjNoRKk2nsTC
9MdyVpiRNa8mGECFolhHr78tx1BrrK9tixz5CUnzzmiWSdxTuY67L9mKaoY1Orba
ubgRRfWAPrgjqf++48VfqrUTXGBNQ1CFKIIkXv/Ohj8zvUhtqCFKedttGZop9yUx
3pOOvXotPWz4t61AxMDc0a2+Wh52DqkYTub38QjHlQL/F/S6FvDZtAGz5uDJqhKv
5UJbuxNLUHQRs/NIzklSefKiEXJlixZdL8ZhD7lxt0Q41BRcisLXEjHu6YTloiCB
Rz5iyggLxdljPShqL5A1y22TOKcGndjdqb/f1xDpz+tvtRdUos2L
-----END CERTIFICATE-----
)PEM";

constexpr char InterLeafCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDdzCCAl+gAwIBAgIUVMxf1yNKqzKw82jO1oKOYP8/ZfMwDQYJKoZIhvcNAQEL
BQAwNTEdMBsGA1UEAwwUVGVzdCBJbnRlcm1lZGlhdGUgQ0ExFDASBgNVBAoMC0Fu
eVBTNSBUZXN0MB4XDTI2MTIxNTA1NDgzN1oXDTM2MTIxMjA1NDgzN1owNzEfMB0G
A1UEAwwWaW50ZXJsZWFmLmV4YW1wbGUudGVzdDEUMBIGA1UECgwLQW55UFM1IFRl
c3QwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQCTrV3Szlh2ggBIenZw
ngLAZiqp7siAVsyx+2jPr+EGgS1esN/0yAj5goQxi2aAQn4de/t1ZttQ8KdE6qi+
o9fr5Na/eejo4C7rRkTDIpZ4HI6S9o0OfSaPy2bXUEyMjAFwLr6VpAU83TzKWHl3
QRsoeKqK1aw9F/8aMRwDcLzHPw/kpSrS3G/H733hLJ3KVPPh84h88YPmF1hlWW9X
ATfiQ/9egrmezm8oIy5F7HAiFsi/FE22CUkxuAWlUpbj7bQ8r9282kO76bL6WFQd
EmS376Kow0E5l7eRsIDCzS5sUcxEGUaU0Ybn1LU4ZENzSw1p4qROw0XEZZC5MEU6
AqZDAgMBAAGjfTB7MAkGA1UdEwQCMAAwCwYDVR0PBAQDAgeAMCEGA1UdEQQaMBiC
FmludGVybGVhZi5leGFtcGxlLnRlc3QwHQYDVR0OBBYEFKK5UYzNBWRHdZFgi+i4
Qcd4Fqh4MB8GA1UdIwQYMBaAFH7+uZBFtpiIuDal2qiqVQ5ApDx9MA0GCSqGSIb3
DQEBCwUAA4IBAQAbyvseSdjq2ekuX03RK5MbgTCViiQy/TIia06eVDxgzCvJy5QT
Yr0u5SHSdIzk3jvHjMv4llVwZ9vlYVv9JIWcnGK5cr7Dkruu7fE+wwKS4RO6NX0F
FeegpDSm2esc++CjXs6muh4aRLElj8RZZriyIe1pDqlSjJltB/orSma6esjnIDzf
dIUsGv9J0dC8pQFyKIl059m6uOsRQK3T74eFuR1WupM1uhyXy/KZxAgwIbZXIsU2
ETKX81nbQhqq4ay+XdKcSmYyL7bmQ5ROkr8dspm0Se//dxs2xo/OJyMKzci7hjyk
2Kj7Ok/gR9egq2yYwoHqHg3lARKfabh+UNuw
-----END CERTIFICATE-----
)PEM";

constexpr char InterCrlPem[] = R"PEM(-----BEGIN X509 CRL-----
MIIBjTB3AgEBMA0GCSqGSIb3DQEBCwUAMDUxHTAbBgNVBAMMFFRlc3QgSW50ZXJt
ZWRpYXRlIENBMRQwEgYDVQQKDAtBbnlQUzUgVGVzdBcNMjYxMjE1MDU0ODM3WhcN
MzYxMjEyMDU0ODM3WqAOMAwwCgYDVR0UBAMCAQIwDQYJKoZIhvcNAQELBQADggEB
AJsc2MU0DlK1GAXeEvbHmHcP0V+DKZUDUSwWo4TFbsDeMRJtyGpedL+sQ2QlQm6j
QGqxdlloI2cjBV8MrelnASGq9CdumOz4rVfZfRIMGWLeiddzlYQhx9mv9Xh1gd1T
59/49ttovxhEL7dXsWzBhzOCOoWNilcQRdOl/cScs8wBzoidv8n8e8ZzLVZNMzKl
mx6J2140d4vgmxxhKhZi+6JYZfUcdz94xc1HpKLzBBDCanc5F6aLHJqgisTwggYG
E0WuS4N98268h4VBbqdCnyh5V+IK9lRmXwGolc86QUtnN06aYFUMFncH5JG41XOa
BRvalFB04GApqXKX63abJo8=
-----END X509 CRL-----
)PEM";

constexpr char PartialWildcardCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDRDCCAiygAwIBAgIUGTqB+Qwx+/G08eXJo8+vT+o8+W8wDQYJKoZIhvcNAQEL
BQAwLTEVMBMGA1UEAwwMVGVzdCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVz
dDAeFw0yNjEyMTUwNTQ4MzdaFw0zNjEyMTIwNTQ4MzdaMB4xHDAaBgNVBAMME2Nu
b25seS5leGFtcGxlLnRlc3QwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIB
AQCTrV3Szlh2ggBIenZwngLAZiqp7siAVsyx+2jPr+EGgS1esN/0yAj5goQxi2aA
Qn4de/t1ZttQ8KdE6qi+o9fr5Na/eejo4C7rRkTDIpZ4HI6S9o0OfSaPy2bXUEyM
jAFwLr6VpAU83TzKWHl3QRsoeKqK1aw9F/8aMRwDcLzHPw/kpSrS3G/H733hLJ3K
VPPh84h88YPmF1hlWW9XATfiQ/9egrmezm8oIy5F7HAiFsi/FE22CUkxuAWlUpbj
7bQ8r9282kO76bL6WFQdEmS376Kow0E5l7eRsIDCzS5sUcxEGUaU0Ybn1LU4ZENz
Sw1p4qROw0XEZZC5MEU6AqZDAgMBAAGjazBpMAkGA1UdEwQCMAAwHAYDVR0RBBUw
E4IRd3d3Ki5leGFtcGxlLnRlc3QwHQYDVR0OBBYEFKK5UYzNBWRHdZFgi+i4Qcd4
Fqh4MB8GA1UdIwQYMBaAFCiCg8zw4qfV+GMrV/tSgfJiONpjMA0GCSqGSIb3DQEB
CwUAA4IBAQCGBwgj4Y/gHsYcsXzb9HkhBX0nn7/7E3YZzFrXJZzIGrQi2E7naQRE
ffJJCh6jLhg3f4NmEVhuPdrlKIjmv8i4apqPssnmwQ5ZQ7ZPZIaD5b2gvhk11mx1
4IutnZiQax6Xj+wDJyuwrQ/YSYkXN99Pj2+l2O8qwAaGOE9egFg+nk6336VrXTyd
LQE8l9V8O32Jc9HZhRFIcm+rEiF7VXiJEcTWTXOxfQ6KPdM6WEiz/2n7GX06NHDK
qKJyub1vD1c0fYLFf/UALmkMghUBzaZSyLUqJSpRctxnV3v0YczQSQU+YeuYlyY0
Gz4tix7jIC0bnW8XzceE3Mwrovdg3WgX
-----END CERTIFICATE-----
)PEM";

constexpr char CnOnlyWildcardCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDKDCCAhCgAwIBAgIUGTqB+Qwx+/G08eXJo8+vT+o8+XAwDQYJKoZIhvcNAQEL
BQAwLTEVMBMGA1UEAwwMVGVzdCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVz
dDAeFw0yNjEyMTUwNTQ4MzdaFw0zNjEyMTIwNTQ4MzdaMCAxHjAcBgNVBAMMFSou
Y25vbmx5LmV4YW1wbGUudGVzdDCCASIwDQYJKoZIhvcNAQEBBQADggEPADCCAQoC
ggEBAJOtXdLOWHaCAEh6dnCeAsBmKqnuyIBWzLH7aM+v4QaBLV6w3/TICPmChDGL
ZoBCfh17+3Vm21Dwp0TqqL6j1+vk1r956OjgLutGRMMilngcjpL2jQ59Jo/LZtdQ
TIyMAXAuvpWkBTzdPMpYeXdBGyh4qorVrD0X/xoxHANwvMc/D+SlKtLcb8fvfeEs
ncpU8+HziHzxg+YXWGVZb1cBN+JD/16CuZ7ObygjLkXscCIWyL8UTbYJSTG4BaVS
luPttDyv3bzaQ7vpsvpYVB0SZLfvoqjDQTmXt5GwgMLNLmxRzEQZRpTRhufUtThk
Q3NLDWnipE7DRcRlkLkwRToCpkMCAwEAAaNNMEswCQYDVR0TBAIwADAdBgNVHQ4E
FgQUorlRjM0FZEd1kWCL6LhBx3gWqHgwHwYDVR0jBBgwFoAUKIKDzPDip9X4YytX
+1KB8mI42mMwDQYJKoZIhvcNAQELBQADggEBAIs4RIE2uohttpuGs6nElXjfnPFy
UfB/3rgcMiCgfBZ/1Z3pLzxc1rxowMABThshVOQOFngkMJqNh5JhI7xU+Tw0QJSW
cYteXTWmD8VqvCeChNFu/kg2OubpFYe1gfNKdVk1JxLrb9HMuLiYKXziMNvkExJ1
ENNyUjVKiLFfz4marKIvNZf3zEnTXJ9/8XwjwOJuJmB/qxpvJelCsU8SNquuX9IG
nMSNLRgKFFydsd+M0mSBcsXr5iWTt0JQyjtx4YnL1AtO/IhPHovDrpeYQxmR8w+N
jSq4kZczQOoriaxCm2QXZkdwGG4+I65NFH4fTMwdCFTJnsoB9YaZrgJZwOM=
-----END CERTIFICATE-----
)PEM";

constexpr char DiffDerSelfSignedCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIBLDCB06ADAgECAgJVqjAKBggqhkjOPQQDAjAVMRMwEQYDVQQDEwpEaWZmRGVy
IENBMB4XDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFowFTETMBEGA1UEAwwK
ZGlmZmRlciBjYTBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABFyFgTvCzfY4181N
i+cAy0x2ycbBsn33Pwy6wT57+Qxm9Q/J+GqcjTUhrtfqdv6Pf5NAzLslCXBc2zTu
VFLK/YmjEzARMA8GA1UdEwEB/wQFMAMBAf8wCgYIKoZIzj0EAwIDSAAwRQIhANFy
Q9hnV+NPXK4EsPxswill/G5Di1bbFntWupyFvJGqAiBlUSx9gCHllh61d48bYb8G
vY0AY8CoxkVeRlVZkTS7Zw==
-----END CERTIFICATE-----
)PEM";

constexpr char DiffDerSelfSignedCrlPem[] = R"PEM(-----BEGIN X509 CRL-----
MIGyMFsCAQEwCgYIKoZIzj0EAwIwFTETMBEGA1UEAxMKRGlmZkRlciBDQRcNMjAw
MTAxMDAwMDAwWhcNNDAwMTAxMDAwMDAwWjAVMBMCAlWqFw0yMDAxMDEwMDAwMDBa
MAoGCCqGSM49BAMCA0cAMEQCIGfU6h+ayWsrHIlQbv/fa38MBXkJ5yEPAEg3nwf2
/63uAiBSW86uTu0mwPp+mllQFV3h0A94907W2r1O0RdBrANRmQ==
-----END X509 CRL-----
)PEM";

constexpr char BadWildcardCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIBdTCCARugAwIBAgICd7swCgYIKoZIzj0EAwIwHTEbMBkGA1UEAwwSdmFsaWQu
ZXhhbXBsZS50ZXN0MB4XDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFowHTEb
MBkGA1UEAwwSdmFsaWQuZXhhbXBsZS50ZXN0MFkwEwYHKoZIzj0CAQYIKoZIzj0D
AQcDQgAEhOFqL68VFKPYziUOywefJGgg7qu6gA6w0r5S012yCf1brNV5zv8OoUyk
S9jHZkUjuLZ6wLM+59mXNNEJN8cPWqNLMEkwDwYDVR0TAQH/BAUwAwEB/zA2BgNV
HREELzAtggYqLmNvbS6CBiouLmNvbYIHKi4yLjMuNIISdmFsaWQuZXhhbXBsZS50
ZXN0MAoGCCqGSM49BAMCA0gAMEUCIQCrxP44AhPuzHCHRulntNuIiPiWuDFPZN1N
uYNUOep3EQIgIqq9ytlRbIWgR+vx9ZKcATuN6WAIbOr4TedcnrIBT34=
-----END CERTIFICATE-----
)PEM";

constexpr char CaCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDTjCCAjagAwIBAgIUD1KWcPQM8gIgOJ6c9mKRNc70w4QwDQYJKoZIhvcNAQEL
BQAwLTEVMBMGA1UEAwwMVGVzdCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVz
dDAeFw0yNjEyMTIwMTM1MTVaFw0zNjEyMDkwMTM1MTVaMC0xFTATBgNVBAMMDFRl
c3QgUm9vdCBDQTEUMBIGA1UECgwLQW55UFM1IFRlc3QwggEiMA0GCSqGSIb3DQEB
AQUAA4IBDwAwggEKAoIBAQCdFOz+ico4h2YonrlZwm/OlosSy+LnjyO0iciwOvMZ
6N21ykiYRBjATqx6M39KEjOPu4nDydqVrGVCuxc0InZ7v5hfOyr7aXPhroTYQhBK
SSdt/hohX1J24BJb7aBJxB0uHVLj3zNcOjrbN0mMDjq7xWgO5cARfaCjxlwEGmg5
SZzD8aKOtSJI7qioh7cK0u4ynVRNZ8WN14B/Kaa7x70MuI7MSZG4HTZaNh5CuaCZ
h0LrK5lZQZyeBNit3yYs8TDwR5GjZNYEqq6mxmKo96WIpr9S6cBZHMYNkLZiXu4r
Qmzmm+g8X63YiltsElfC2ktDrnbbXeMFsvnfqJz0m1xXAgMBAAGjZjBkMBIGA1Ud
EwEB/wQIMAYBAf8CAQEwDgYDVR0PAQH/BAQDAgEGMB0GA1UdDgQWBBQogoPM8OKn
1fhjK1f7UoHyYjjaYzAfBgNVHSMEGDAWgBQogoPM8OKn1fhjK1f7UoHyYjjaYzAN
BgkqhkiG9w0BAQsFAAOCAQEAdIHXWw3KAqb4pYj7m2mfqQXzUJLrobn8KVSICjQb
Q5AJv1sjK9VQE7fp1/cuV7U7VqfBunY0nYAnA++uVQBU5w8QwYwmruOLW7cthbZ+
100zAOExUqloVDxYnFtl+s4ig6FKzsC7d/r3jK2BH+zbBxtCf6d+6/U+WztHTaJh
cME0HcMtPBZspt68ON1mk2nbXCW/oxGMPYchMi7JY73yRL3pavOa1SIi3h0LDPIS
YxAJXQOyrR45nEbMTH46bJk1M9HwIe0Nq7Msrbek74OkbJ23COSOmNYBK+dIZwId
E/dwh/VEwuQWgKPcXrZowAlRtobUcbEar4Sg7VAHpV+KXA==
-----END CERTIFICATE-----
)PEM";

constexpr char CaKeyPem[] = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQCdFOz+ico4h2Yo
nrlZwm/OlosSy+LnjyO0iciwOvMZ6N21ykiYRBjATqx6M39KEjOPu4nDydqVrGVC
uxc0InZ7v5hfOyr7aXPhroTYQhBKSSdt/hohX1J24BJb7aBJxB0uHVLj3zNcOjrb
N0mMDjq7xWgO5cARfaCjxlwEGmg5SZzD8aKOtSJI7qioh7cK0u4ynVRNZ8WN14B/
Kaa7x70MuI7MSZG4HTZaNh5CuaCZh0LrK5lZQZyeBNit3yYs8TDwR5GjZNYEqq6m
xmKo96WIpr9S6cBZHMYNkLZiXu4rQmzmm+g8X63YiltsElfC2ktDrnbbXeMFsvnf
qJz0m1xXAgMBAAECggEAIJ2/t/qUarhyleyfP+wHmzXXGsgLDVnDaDFT4oPbBn47
ywt9l2BMY2Hynk0jGRY+bpHaQTUglgN94yVF5CVjxL47vUpj2mBDF5FNNDpDd6lI
7qXcdyF71gMgzMXCio6WIIUmOPqXh4bvwaTxOIub1nFe8fjysK8NM/R0FsYE7h/v
Xp8vWxNNiAyrqkv/cXqWKSYQ+8TZSG3kTfWTbN6hrVqCjMkE4AHbdIrfwI+f+xp/
XHFVZgJ4/7Dvr6usrHqCDtKfY0TBAnExHmhV5QsN0qzmjsER6NQrYiZeuMkPOJ3Z
tuskK6JKJnskYw6lusMTgVDl5ptL2w+CDHi08GpOQQKBgQDWXs1EMMbrDe21zQjE
BvqxY6E9RpiS4sGUOuq+5n4zEXcJTZIRfTSn1l/rLIMvWAY55ujXIypPNzHE3TXm
q3Spi+lN/ZcYE1K/0jhaSAHJoKH+NJ6UkwTzqPevvrDNHfN/zfJ0iQDfJe6vyACx
m8Gss7cAcm9n+dgnq+fK7RLC6wKBgQC7lhTnuwoygH4+uor03lUCMaINDyCseUkn
fbOETo0kBKidlpRAsy55UxsyuJ0SsNPDgXalemuZ0JbjpM1v0DaS9JwAtwiBwguQ
BeQwKPTm734Ir/v+46CL/Z97JFyO4p8ZQOeM226mzP8YyXx9MLaGs2bY2JRvfR4m
Gyt/iNO5RQKBgE9o3Nb2zqkCBt2Cr02WXEVb573AKgK3dwgG7zB6R6N5Q8QxdPt/
iwLlWbDPU2U1UVEfpX8UarbfdlM7spzZRKUNzAX0+4SSm+Os5u0ioW7kTz3QljHp
aDsui1oR5IKHJs1gKAFdQvJmpc195Cvmy87C3/aNbZFxrs27U2kLexizAoGAPqH7
1Ou0mewhOtyaLOxXQeZEj0uvwyaz8EWePNzlb1NG4Wc3lOq+56+B80uE1orICg0e
Cl53suHcn6GVHnJM5oBZ3js+0eRya+IrsJDcRIdOc6Qe5ZonLta9+yXG6cZtDMeJ
CJTzuynTOvl7YWl0aEFaY6jc1uTVvi9wNKMA3mkCgYBUlHfUkIHrSVJR5RgUkIuL
UYRyfZaq+nQdsMIHLOVzp8hiWUX0NDiPH/XdeRIeUGYE7t8yFqfMLe8qIkTHCKKt
N4B1OyCdjXG5MUxBam1rfTNU1JAsJiiBn3aZ5stv8GIfnV3kgsrBRO8OaImccPyD
9ftFKyeTZEmIX3kStGm5Yw==
-----END PRIVATE KEY-----
)PEM";

constexpr char LeafRsaCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIDhjCCAm6gAwIBAgICEAEwDQYJKoZIhvcNAQELBQAwLTEVMBMGA1UEAwwMVGVz
dCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVzdDAeFw0yNjEyMTIwMTM1MTVa
Fw0zNjEyMDkwMTM1MTVaMC0xFTATBgNVBAMMDGV4YW1wbGUudGVzdDEUMBIGA1UE
CgwLQW55UFM1IExlYWYwggEiMA0GCSqGSIb3DQEBAQUAA4IBDwAwggEKAoIBAQDC
b9A6JIJbf8tCcgYaP+MBvQMQ5ciuQBK4pm1Li39Il0Ua1SF7YR5wFP02p5lxWY0j
h5dRbR1N5ngL/Qfxp8A6XcCu/LiKDZF6LkXLCU8ePIsTume+CkV+qdZigytVRUYC
Qslr8eCQk+YPir63ZFJfseXGQXQjtbtPbGlx3rx3iveAhvu0KXre/oR/UlUCKOMb
5hJQwjnP7hqrZnyMBJxq1CWVaSAxj+hRqwVanNAA44InixIOOrFIft9Nuq+YBp3v
pCyod0WF+wE9jj3V2slB/LbU5beop2BrhpVKR2zFkPhFxLJ8CUguVurOCQmztmQV
cCb3l5u/hhq3Ap4DxnVlAgMBAAGjga8wgawwDAYDVR0TAQH/BAIwADAOBgNVHQ8B
Af8EBAMCBaAwHQYDVR0lBBYwFAYIKwYBBQUHAwEGCCsGAQUFBwMCMC0GA1UdEQQm
MCSCDGV4YW1wbGUudGVzdIIOKi5leGFtcGxlLnRlc3SHBH8AAAEwHQYDVR0OBBYE
FKhhhrfpL5Rg5eIjAldmn4Zy+f+sMB8GA1UdIwQYMBaAFCiCg8zw4qfV+GMrV/tS
gfJiONpjMA0GCSqGSIb3DQEBCwUAA4IBAQAg3wnK80pC7F60Ym1Y07oSgBdgvQa7
eCRfiA9bErT66DjsorNJoh59FKSROlLAYvmt0K7cTTQeubSm3x2KOw0HKQSfBCB9
tC6AxVd3/m1NUvEyml7D/MnANz5ZR5/52NXfmcni9yoCsCL/akn/9c9JqPXS5xV5
k9KnQ6WE/QhcMhXNR4rHrJMiGmIPWisZPml0+UhYnu9AM5MJ6PO6dMZlf0nU84Iq
WLs3OOle69KPNUHi3nIwgkF2q0wAUdhL0mQa3tmR4UMsR9rurThIpIr2vPvxj42i
Yr12ZhBW7WMmQIP/JyO7GD8VHLogKbHzDORZqq1U4kogAWBOp07AERKo
-----END CERTIFICATE-----
)PEM";

constexpr char LeafRsaKeyPem[] = R"PEM(-----BEGIN PRIVATE KEY-----
MIIEuwIBADANBgkqhkiG9w0BAQEFAASCBKUwggShAgEAAoIBAQDCb9A6JIJbf8tC
cgYaP+MBvQMQ5ciuQBK4pm1Li39Il0Ua1SF7YR5wFP02p5lxWY0jh5dRbR1N5ngL
/Qfxp8A6XcCu/LiKDZF6LkXLCU8ePIsTume+CkV+qdZigytVRUYCQslr8eCQk+YP
ir63ZFJfseXGQXQjtbtPbGlx3rx3iveAhvu0KXre/oR/UlUCKOMb5hJQwjnP7hqr
ZnyMBJxq1CWVaSAxj+hRqwVanNAA44InixIOOrFIft9Nuq+YBp3vpCyod0WF+wE9
jj3V2slB/LbU5beop2BrhpVKR2zFkPhFxLJ8CUguVurOCQmztmQVcCb3l5u/hhq3
Ap4DxnVlAgMBAAECgf8eiMOxco3H5X2or+Vu9K44hl4NHE4DRqvFprAwPjfr5ce5
m/0YPQkRkO4lGUiGcyVuXaje0R3TX7SWLWEqNJ/+61lTl0DLghDIrQzn9NbxAN0b
mWwgAMIgeJJfQAmtNGC/ybZNmsa6oZQNUmYddJJ0KKHbn7D61eXBdCXcv3tBLr0V
0koZmvHvD355mxieeIpyHKs+5LqmshfBLbnumofOmS1/F9MwEfJvzEC2FGHhjXrx
DkTIQju6xrIJRbw/18C7AN5+ZJ1BARFOP+k30RG+5b5nTTD25wnHGTic3/9gK1OO
vm5pt6OthroaVl+8gKqW8yPkar2CRr1tZM/AbVMCgYEA//MI6puXZMhSeCi8k9yo
OV/O8XYICiLlqlAQfefSY/UPUomVSrTNk1EwedmIv7BAzmoV+cR1ooASzEGoPKJO
4sC968qhMBpHMToyXz0/kwdXfca5az1v8odz6w6KiGhPM+KBDOVvZ1PCJvwB/eco
L6i66/z5S1G8LYBQBzCpab8CgYEAwnmpobsEEwABWmrx+jqWnug1NEL3nV06FePk
A3GmHF/HrNalIIrD4hTGsplhFdB9dwZfBH7cRzhmRR5Y6oRoduivflMsvLasLAHa
4IXcPkPObA9Y9RrZyhumw9JQ+HPx1JVqGJXpqHhKE7aZDIjCXlibahukWrX3J0qr
j53gwdsCgYBrZiPbriY82AIjAZT/xpugV5+SmqCNAE+2w5nn+xrBbtdbHvhSPMP2
iR76Qlmrdd37v3AxOkrSQUOiCfr6VnEbnR0UkBZLBPvSoET6ycyfeXkxAe5UHZeY
AVaWz6c5zetOLkFQlAXHKdJSYXTEgfbO6NJmq+Q/wrBft3PdUIIGKQKBgE0jStie
wIf0yZSetOpnENVpD6lyIptlniOOqCOBkbzRdPcmkIru37GuQf4Xfn3Tm+B5Q3ka
BK+vPEmQNv6WlIUN2IZH4YfdAT/XYIUMM4bzCE6ua7+U7ewPub8Ujg9ule6XcWTd
Gbg8Nk3JcL2bBVW82bBl1HQylx0brh8iJUNfAoGBAK83fnQgOb9HCp6yQ4nBLHzG
lesUHmb4Yv8+IpLbDRDjcVqo2fHBjL4Mj678GpgWLz6q5xNW9BW/EsosPo5kQQYn
kh5Xn9anR5PuKQtALsMcF/c29xn/CJ0fQxGEUuj1gzs2wYfh4JMyBhCn8KL/DkE6
5MTJ4YQ8xZ05oZPPHYuC
-----END PRIVATE KEY-----
)PEM";

constexpr char LeafEcCertPem[] = R"PEM(-----BEGIN CERTIFICATE-----
MIICvDCCAaSgAwIBAgICEAIwDQYJKoZIhvcNAQELBQAwLTEVMBMGA1UEAwwMVGVz
dCBSb290IENBMRQwEgYDVQQKDAtBbnlQUzUgVGVzdDAeFw0yNjEyMTIwMTM1MTZa
Fw0zNjEyMDkwMTM1MTZaMC4xGDAWBgNVBAMMD2VjLmV4YW1wbGUudGVzdDESMBAG
A1UECgwJQW55UFM1IEVDMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAE00ydu7bj
rY9o647cJs86FScR4oMmiYvYDIFiDcDEGFEOV1w30rQmoLjqDTQ63KtC7FL9Vt5b
lGBg2i4rKXcIRqOBrzCBrDAMBgNVHRMBAf8EAjAAMA4GA1UdDwEB/wQEAwIFoDAd
BgNVHSUEFjAUBggrBgEFBQcDAQYIKwYBBQUHAwIwLQYDVR0RBCYwJIIMZXhhbXBs
ZS50ZXN0gg4qLmV4YW1wbGUudGVzdIcEfwAAATAdBgNVHQ4EFgQUenfmwRQurkE2
NSihe6RPIQnbDPEwHwYDVR0jBBgwFoAUKIKDzPDip9X4YytX+1KB8mI42mMwDQYJ
KoZIhvcNAQELBQADggEBAG8MvxMOxkuLYfKv6bbRWhrxKD0gHOOcm2Va8XQpcFVq
NCHfSIL+unx0lnXX3wZLe/0ALzMlpzK1Bsy9PhmwchZHGgAC/RZPtYjsjEgLaENg
ZduqpYmofYVkhjRq4CIM8esK4utA27CmSt/db9qdtkyJ2qvO7MiwH2oONP1kbqW9
UfO0dX8SdQ5sMJ2Qfip6BtGJIi4SInIUMmIFMHEpcdoHOCQ8t3TnBLoo1AZQPpiA
TTtPCg09/zbMl8Sf6ra4NppAInlty5iOOCxhhB46taenl0LSV2IV11VT5DWjkpPU
5/0FkljR5/kDKPkjQpRXy1siVoFGEWpR9i/xW9FgntM=
-----END CERTIFICATE-----
)PEM";

constexpr char LeafEcKeyPem[] = R"PEM(-----BEGIN EC PRIVATE KEY-----
MHcCAQEEIBqqziRslLGRSbpk1Af7XxPnGenSbbHqR6P1fCV+rgK1oAoGCCqGSM49
AwEHoUQDQgAE00ydu7bjrY9o647cJs86FScR4oMmiYvYDIFiDcDEGFEOV1w30rQm
oLjqDTQ63KtC7FL9Vt5blGBg2i4rKXcIRg==
-----END EC PRIVATE KEY-----
)PEM";

constexpr char CaCrlPem[] = R"PEM(-----BEGIN X509 CRL-----
MIIBnTCBhgIBATANBgkqhkiG9w0BAQsFADAtMRUwEwYDVQQDDAxUZXN0IFJvb3Qg
Q0ExFDASBgNVBAoMC0FueVBTNSBUZXN0Fw0yNjEyMTIwMTM1MTZaFw0zNjEyMDkw
MTM1MTZaMBUwEwICEAEXDTI2MDEwMTAwMDAwMFqgDjAMMAoGA1UdFAQDAgEBMA0G
CSqGSIb3DQEBCwUAA4IBAQBWzmPGthOEqHZlGZA3HjuO6lma+4Qa4oN2vXnNmnIQ
wyv6PnJWsemggg3Hu76w7P9FWeZhkJZr4BbcjUXcEidhkbQHK59TFx1qgivtLdgR
OsR3GesV9PKvKSrSc5eE/g2OWC2vKP7Tixzixzk9UslcrJ2qGWFh45VydpBn9LUX
6PTJz4sZH4v0YJe48BR9GnRfLyHI+uB+x4yZ5nuo7XPm+cQCkifLKz4OrmvWs9DC
+HpI0WPzSXtnkO+/hdwrE8vbTjd0VSr5TjpQ4R9B4jS8cvKDakuU8r28c1HFSxWu
LMeF2He4/CwgGPI7/cJUfide/oMYCjEqM/lTdMn5Gb/h
-----END X509 CRL-----
)PEM";

constexpr unsigned char LeafRsaCertDer[] = {0x30,0x82,0x03,0x86,0x30,0x82,0x02,0x6e,0xa0,0x03,0x02,0x01,0x02,0x02,0x02,0x10,0x01,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x30,0x2d,0x31,0x15,0x30,0x13,0x06,0x03,0x55,0x04,0x03,0x0c,0x0c,0x54,0x65,0x73,0x74,0x20,0x52,0x6f,0x6f,0x74,0x20,0x43,0x41,0x31,0x14,0x30,0x12,0x06,0x03,0x55,0x04,0x0a,0x0c,0x0b,0x41,0x6e,0x79,0x50,0x53,0x35,0x20,0x54,0x65,0x73,0x74,0x30,0x1e,0x17,0x0d,0x32,0x36,0x31,0x32,0x31,0x32,0x30,0x31,0x33,0x35,0x31,0x35,0x5a,0x17,0x0d,0x33,0x36,0x31,0x32,0x30,0x39,0x30,0x31,0x33,0x35,0x31,0x35,0x5a,0x30,0x2d,0x31,0x15,0x30,0x13,0x06,0x03,0x55,0x04,0x03,0x0c,0x0c,0x65,0x78,0x61,0x6d,0x70,0x6c,0x65,0x2e,0x74,0x65,0x73,0x74,0x31,0x14,0x30,0x12,0x06,0x03,0x55,0x04,0x0a,0x0c,0x0b,0x41,0x6e,0x79,0x50,0x53,0x35,0x20,0x4c,0x65,0x61,0x66,0x30,0x82,0x01,0x22,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01,0x05,0x00,0x03,0x82,0x01,0x0f,0x00,0x30,0x82,0x01,0x0a,0x02,0x82,0x01,0x01,0x00,0xc2,0x6f,0xd0,0x3a,0x24,0x82,0x5b,0x7f,0xcb,0x42,0x72,0x06,0x1a,0x3f,0xe3,0x01,0xbd,0x03,0x10,0xe5,0xc8,0xae,0x40,0x12,0xb8,0xa6,0x6d,0x4b,0x8b,0x7f,0x48,0x97,0x45,0x1a,0xd5,0x21,0x7b,0x61,0x1e,0x70,0x14,0xfd,0x36,0xa7,0x99,0x71,0x59,0x8d,0x23,0x87,0x97,0x51,0x6d,0x1d,0x4d,0xe6,0x78,0x0b,0xfd,0x07,0xf1,0xa7,0xc0,0x3a,0x5d,0xc0,0xae,0xfc,0xb8,0x8a,0x0d,0x91,0x7a,0x2e,0x45,0xcb,0x09,0x4f,0x1e,0x3c,0x8b,0x13,0xba,0x67,0xbe,0x0a,0x45,0x7e,0xa9,0xd6,0x62,0x83,0x2b,0x55,0x45,0x46,0x02,0x42,0xc9,0x6b,0xf1,0xe0,0x90,0x93,0xe6,0x0f,0x8a,0xbe,0xb7,0x64,0x52,0x5f,0xb1,0xe5,0xc6,0x41,0x74,0x23,0xb5,0xbb,0x4f,0x6c,0x69,0x71,0xde,0xbc,0x77,0x8a,0xf7,0x80,0x86,0xfb,0xb4,0x29,0x7a,0xde,0xfe,0x84,0x7f,0x52,0x55,0x02,0x28,0xe3,0x1b,0xe6,0x12,0x50,0xc2,0x39,0xcf,0xee,0x1a,0xab,0x66,0x7c,0x8c,0x04,0x9c,0x6a,0xd4,0x25,0x95,0x69,0x20,0x31,0x8f,0xe8,0x51,0xab,0x05,0x5a,0x9c,0xd0,0x00,0xe3,0x82,0x27,0x8b,0x12,0x0e,0x3a,0xb1,0x48,0x7e,0xdf,0x4d,0xba,0xaf,0x98,0x06,0x9d,0xef,0xa4,0x2c,0xa8,0x77,0x45,0x85,0xfb,0x01,0x3d,0x8e,0x3d,0xd5,0xda,0xc9,0x41,0xfc,0xb6,0xd4,0xe5,0xb7,0xa8,0xa7,0x60,0x6b,0x86,0x95,0x4a,0x47,0x6c,0xc5,0x90,0xf8,0x45,0xc4,0xb2,0x7c,0x09,0x48,0x2e,0x56,0xea,0xce,0x09,0x09,0xb3,0xb6,0x64,0x15,0x70,0x26,0xf7,0x97,0x9b,0xbf,0x86,0x1a,0xb7,0x02,0x9e,0x03,0xc6,0x75,0x65,0x02,0x03,0x01,0x00,0x01,0xa3,0x81,0xaf,0x30,0x81,0xac,0x30,0x0c,0x06,0x03,0x55,0x1d,0x13,0x01,0x01,0xff,0x04,0x02,0x30,0x00,0x30,0x0e,0x06,0x03,0x55,0x1d,0x0f,0x01,0x01,0xff,0x04,0x04,0x03,0x02,0x05,0xa0,0x30,0x1d,0x06,0x03,0x55,0x1d,0x25,0x04,0x16,0x30,0x14,0x06,0x08,0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x01,0x06,0x08,0x2b,0x06,0x01,0x05,0x05,0x07,0x03,0x02,0x30,0x2d,0x06,0x03,0x55,0x1d,0x11,0x04,0x26,0x30,0x24,0x82,0x0c,0x65,0x78,0x61,0x6d,0x70,0x6c,0x65,0x2e,0x74,0x65,0x73,0x74,0x82,0x0e,0x2a,0x2e,0x65,0x78,0x61,0x6d,0x70,0x6c,0x65,0x2e,0x74,0x65,0x73,0x74,0x87,0x04,0x7f,0x00,0x00,0x01,0x30,0x1d,0x06,0x03,0x55,0x1d,0x0e,0x04,0x16,0x04,0x14,0xa8,0x61,0x86,0xb7,0xe9,0x2f,0x94,0x60,0xe5,0xe2,0x23,0x02,0x57,0x66,0x9f,0x86,0x72,0xf9,0xff,0xac,0x30,0x1f,0x06,0x03,0x55,0x1d,0x23,0x04,0x18,0x30,0x16,0x80,0x14,0x28,0x82,0x83,0xcc,0xf0,0xe2,0xa7,0xd5,0xf8,0x63,0x2b,0x57,0xfb,0x52,0x81,0xf2,0x62,0x38,0xda,0x63,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x03,0x82,0x01,0x01,0x00,0x20,0xdf,0x09,0xca,0xf3,0x4a,0x42,0xec,0x5e,0xb4,0x62,0x6d,0x58,0xd3,0xba,0x12,0x80,0x17,0x60,0xbd,0x06,0xbb,0x78,0x24,0x5f,0x88,0x0f,0x5b,0x12,0xb4,0xfa,0xe8,0x38,0xec,0xa2,0xb3,0x49,0xa2,0x1e,0x7d,0x14,0xa4,0x91,0x3a,0x52,0xc0,0x62,0xf9,0xad,0xd0,0xae,0xdc,0x4d,0x34,0x1e,0xb9,0xb4,0xa6,0xdf,0x1d,0x8a,0x3b,0x0d,0x07,0x29,0x04,0x9f,0x04,0x20,0x7d,0xb4,0x2e,0x80,0xc5,0x57,0x77,0xfe,0x6d,0x4d,0x52,0xf1,0x32,0x9a,0x5e,0xc3,0xfc,0xc9,0xc0,0x37,0x3e,0x59,0x47,0x9f,0xf9,0xd8,0xd5,0xdf,0x99,0xc9,0xe2,0xf7,0x2a,0x02,0xb0,0x22,0xff,0x6a,0x49,0xff,0xf5,0xcf,0x49,0xa8,0xf5,0xd2,0xe7,0x15,0x79,0x93,0xd2,0xa7,0x43,0xa5,0x84,0xfd,0x08,0x5c,0x32,0x15,0xcd,0x47,0x8a,0xc7,0xac,0x93,0x22,0x1a,0x62,0x0f,0x5a,0x2b,0x19,0x3e,0x69,0x74,0xf9,0x48,0x58,0x9e,0xef,0x40,0x33,0x93,0x09,0xe8,0xf3,0xba,0x74,0xc6,0x65,0x7f,0x49,0xd4,0xf3,0x82,0x2a,0x58,0xbb,0x37,0x38,0xe9,0x5e,0xeb,0xd2,0x8f,0x35,0x41,0xe2,0xde,0x72,0x30,0x82,0x41,0x76,0xab,0x4c,0x00,0x51,0xd8,0x4b,0xd2,0x64,0x1a,0xde,0xd9,0x91,0xe1,0x43,0x2c,0x47,0xda,0xee,0xad,0x38,0x48,0xa4,0x8a,0xf6,0xbc,0xfb,0xf1,0x8f,0x8d,0xa2,0x62,0xbd,0x76,0x66,0x10,0x56,0xed,0x63,0x26,0x40,0x83,0xff,0x27,0x23,0xbb,0x18,0x3f,0x15,0x1c,0xba,0x20,0x29,0xb1,0xf3,0x0c,0xe4,0x59,0xaa,0xad,0x54,0xe2,0x4a,0x20,0x01,0x60,0x4e,0xa7,0x4e,0xc0,0x11,0x12,0xa8};

constexpr unsigned char LeafRsaKeyDer[] = {0x30,0x82,0x04,0xbb,0x02,0x01,0x00,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x01,0x05,0x00,0x04,0x82,0x04,0xa5,0x30,0x82,0x04,0xa1,0x02,0x01,0x00,0x02,0x82,0x01,0x01,0x00,0xc2,0x6f,0xd0,0x3a,0x24,0x82,0x5b,0x7f,0xcb,0x42,0x72,0x06,0x1a,0x3f,0xe3,0x01,0xbd,0x03,0x10,0xe5,0xc8,0xae,0x40,0x12,0xb8,0xa6,0x6d,0x4b,0x8b,0x7f,0x48,0x97,0x45,0x1a,0xd5,0x21,0x7b,0x61,0x1e,0x70,0x14,0xfd,0x36,0xa7,0x99,0x71,0x59,0x8d,0x23,0x87,0x97,0x51,0x6d,0x1d,0x4d,0xe6,0x78,0x0b,0xfd,0x07,0xf1,0xa7,0xc0,0x3a,0x5d,0xc0,0xae,0xfc,0xb8,0x8a,0x0d,0x91,0x7a,0x2e,0x45,0xcb,0x09,0x4f,0x1e,0x3c,0x8b,0x13,0xba,0x67,0xbe,0x0a,0x45,0x7e,0xa9,0xd6,0x62,0x83,0x2b,0x55,0x45,0x46,0x02,0x42,0xc9,0x6b,0xf1,0xe0,0x90,0x93,0xe6,0x0f,0x8a,0xbe,0xb7,0x64,0x52,0x5f,0xb1,0xe5,0xc6,0x41,0x74,0x23,0xb5,0xbb,0x4f,0x6c,0x69,0x71,0xde,0xbc,0x77,0x8a,0xf7,0x80,0x86,0xfb,0xb4,0x29,0x7a,0xde,0xfe,0x84,0x7f,0x52,0x55,0x02,0x28,0xe3,0x1b,0xe6,0x12,0x50,0xc2,0x39,0xcf,0xee,0x1a,0xab,0x66,0x7c,0x8c,0x04,0x9c,0x6a,0xd4,0x25,0x95,0x69,0x20,0x31,0x8f,0xe8,0x51,0xab,0x05,0x5a,0x9c,0xd0,0x00,0xe3,0x82,0x27,0x8b,0x12,0x0e,0x3a,0xb1,0x48,0x7e,0xdf,0x4d,0xba,0xaf,0x98,0x06,0x9d,0xef,0xa4,0x2c,0xa8,0x77,0x45,0x85,0xfb,0x01,0x3d,0x8e,0x3d,0xd5,0xda,0xc9,0x41,0xfc,0xb6,0xd4,0xe5,0xb7,0xa8,0xa7,0x60,0x6b,0x86,0x95,0x4a,0x47,0x6c,0xc5,0x90,0xf8,0x45,0xc4,0xb2,0x7c,0x09,0x48,0x2e,0x56,0xea,0xce,0x09,0x09,0xb3,0xb6,0x64,0x15,0x70,0x26,0xf7,0x97,0x9b,0xbf,0x86,0x1a,0xb7,0x02,0x9e,0x03,0xc6,0x75,0x65,0x02,0x03,0x01,0x00,0x01,0x02,0x81,0xff,0x1e,0x88,0xc3,0xb1,0x72,0x8d,0xc7,0xe5,0x7d,0xa8,0xaf,0xe5,0x6e,0xf4,0xae,0x38,0x86,0x5e,0x0d,0x1c,0x4e,0x03,0x46,0xab,0xc5,0xa6,0xb0,0x30,0x3e,0x37,0xeb,0xe5,0xc7,0xb9,0x9b,0xfd,0x18,0x3d,0x09,0x11,0x90,0xee,0x25,0x19,0x48,0x86,0x73,0x25,0x6e,0x5d,0xa8,0xde,0xd1,0x1d,0xd3,0x5f,0xb4,0x96,0x2d,0x61,0x2a,0x34,0x9f,0xfe,0xeb,0x59,0x53,0x97,0x40,0xcb,0x82,0x10,0xc8,0xad,0x0c,0xe7,0xf4,0xd6,0xf1,0x00,0xdd,0x1b,0x99,0x6c,0x20,0x00,0xc2,0x20,0x78,0x92,0x5f,0x40,0x09,0xad,0x34,0x60,0xbf,0xc9,0xb6,0x4d,0x9a,0xc6,0xba,0xa1,0x94,0x0d,0x52,0x66,0x1d,0x74,0x92,0x74,0x28,0xa1,0xdb,0x9f,0xb0,0xfa,0xd5,0xe5,0xc1,0x74,0x25,0xdc,0xbf,0x7b,0x41,0x2e,0xbd,0x15,0xd2,0x4a,0x19,0x9a,0xf1,0xef,0x0f,0x7e,0x79,0x9b,0x18,0x9e,0x78,0x8a,0x72,0x1c,0xab,0x3e,0xe4,0xba,0xa6,0xb2,0x17,0xc1,0x2d,0xb9,0xee,0x9a,0x87,0xce,0x99,0x2d,0x7f,0x17,0xd3,0x30,0x11,0xf2,0x6f,0xcc,0x40,0xb6,0x14,0x61,0xe1,0x8d,0x7a,0xf1,0x0e,0x44,0xc8,0x42,0x3b,0xba,0xc6,0xb2,0x09,0x45,0xbc,0x3f,0xd7,0xc0,0xbb,0x00,0xde,0x7e,0x64,0x9d,0x41,0x01,0x11,0x4e,0x3f,0xe9,0x37,0xd1,0x11,0xbe,0xe5,0xbe,0x67,0x4d,0x30,0xf6,0xe7,0x09,0xc7,0x19,0x38,0x9c,0xdf,0xff,0x60,0x2b,0x53,0x8e,0xbe,0x6e,0x69,0xb7,0xa3,0xad,0x86,0xba,0x1a,0x56,0x5f,0xbc,0x80,0xaa,0x96,0xf3,0x23,0xe4,0x6a,0xbd,0x82,0x46,0xbd,0x6d,0x64,0xcf,0xc0,0x6d,0x53,0x02,0x81,0x81,0x00,0xff,0xf3,0x08,0xea,0x9b,0x97,0x64,0xc8,0x52,0x78,0x28,0xbc,0x93,0xdc,0xa8,0x39,0x5f,0xce,0xf1,0x76,0x08,0x0a,0x22,0xe5,0xaa,0x50,0x10,0x7d,0xe7,0xd2,0x63,0xf5,0x0f,0x52,0x89,0x95,0x4a,0xb4,0xcd,0x93,0x51,0x30,0x79,0xd9,0x88,0xbf,0xb0,0x40,0xce,0x6a,0x15,0xf9,0xc4,0x75,0xa2,0x80,0x12,0xcc,0x41,0xa8,0x3c,0xa2,0x4e,0xe2,0xc0,0xbd,0xeb,0xca,0xa1,0x30,0x1a,0x47,0x31,0x3a,0x32,0x5f,0x3d,0x3f,0x93,0x07,0x57,0x7d,0xc6,0xb9,0x6b,0x3d,0x6f,0xf2,0x87,0x73,0xeb,0x0e,0x8a,0x88,0x68,0x4f,0x33,0xe2,0x81,0x0c,0xe5,0x6f,0x67,0x53,0xc2,0x26,0xfc,0x01,0xfd,0xe7,0x28,0x2f,0xa8,0xba,0xeb,0xfc,0xf9,0x4b,0x51,0xbc,0x2d,0x80,0x50,0x07,0x30,0xa9,0x69,0xbf,0x02,0x81,0x81,0x00,0xc2,0x79,0xa9,0xa1,0xbb,0x04,0x13,0x00,0x01,0x5a,0x6a,0xf1,0xfa,0x3a,0x96,0x9e,0xe8,0x35,0x34,0x42,0xf7,0x9d,0x5d,0x3a,0x15,0xe3,0xe4,0x03,0x71,0xa6,0x1c,0x5f,0xc7,0xac,0xd6,0xa5,0x20,0x8a,0xc3,0xe2,0x14,0xc6,0xb2,0x99,0x61,0x15,0xd0,0x7d,0x77,0x06,0x5f,0x04,0x7e,0xdc,0x47,0x38,0x66,0x45,0x1e,0x58,0xea,0x84,0x68,0x76,0xe8,0xaf,0x7e,0x53,0x2c,0xbc,0xb6,0xac,0x2c,0x01,0xda,0xe0,0x85,0xdc,0x3e,0x43,0xce,0x6c,0x0f,0x58,0xf5,0x1a,0xd9,0xca,0x1b,0xa6,0xc3,0xd2,0x50,0xf8,0x73,0xf1,0xd4,0x95,0x6a,0x18,0x95,0xe9,0xa8,0x78,0x4a,0x13,0xb6,0x99,0x0c,0x88,0xc2,0x5e,0x58,0x9b,0x6a,0x1b,0xa4,0x5a,0xb5,0xf7,0x27,0x4a,0xab,0x8f,0x9d,0xe0,0xc1,0xdb,0x02,0x81,0x80,0x6b,0x66,0x23,0xdb,0xae,0x26,0x3c,0xd8,0x02,0x23,0x01,0x94,0xff,0xc6,0x9b,0xa0,0x57,0x9f,0x92,0x9a,0xa0,0x8d,0x00,0x4f,0xb6,0xc3,0x99,0xe7,0xfb,0x1a,0xc1,0x6e,0xd7,0x5b,0x1e,0xf8,0x52,0x3c,0xc3,0xf6,0x89,0x1e,0xfa,0x42,0x59,0xab,0x75,0xdd,0xfb,0xbf,0x70,0x31,0x3a,0x4a,0xd2,0x41,0x43,0xa2,0x09,0xfa,0xfa,0x56,0x71,0x1b,0x9d,0x1d,0x14,0x90,0x16,0x4b,0x04,0xfb,0xd2,0xa0,0x44,0xfa,0xc9,0xcc,0x9f,0x79,0x79,0x31,0x01,0xee,0x54,0x1d,0x97,0x98,0x01,0x56,0x96,0xcf,0xa7,0x39,0xcd,0xeb,0x4e,0x2e,0x41,0x50,0x94,0x05,0xc7,0x29,0xd2,0x52,0x61,0x74,0xc4,0x81,0xf6,0xce,0xe8,0xd2,0x66,0xab,0xe4,0x3f,0xc2,0xb0,0x5f,0xb7,0x73,0xdd,0x50,0x82,0x06,0x29,0x02,0x81,0x80,0x4d,0x23,0x4a,0xd8,0x9e,0xc0,0x87,0xf4,0xc9,0x94,0x9e,0xb4,0xea,0x67,0x10,0xd5,0x69,0x0f,0xa9,0x72,0x22,0x9b,0x65,0x9e,0x23,0x8e,0xa8,0x23,0x81,0x91,0xbc,0xd1,0x74,0xf7,0x26,0x90,0x8a,0xee,0xdf,0xb1,0xae,0x41,0xfe,0x17,0x7e,0x7d,0xd3,0x9b,0xe0,0x79,0x43,0x79,0x1a,0x04,0xaf,0xaf,0x3c,0x49,0x90,0x36,0xfe,0x96,0x94,0x85,0x0d,0xd8,0x86,0x47,0xe1,0x87,0xdd,0x01,0x3f,0xd7,0x60,0x85,0x0c,0x33,0x86,0xf3,0x08,0x4e,0xae,0x6b,0xbf,0x94,0xed,0xec,0x0f,0xb9,0xbf,0x14,0x8e,0x0f,0x6e,0x95,0xee,0x97,0x71,0x64,0xdd,0x19,0xb8,0x3c,0x36,0x4d,0xc9,0x70,0xbd,0x9b,0x05,0x55,0xbc,0xd9,0xb0,0x65,0xd4,0x74,0x32,0x97,0x1d,0x1b,0xae,0x1f,0x22,0x25,0x43,0x5f,0x02,0x81,0x81,0x00,0xaf,0x37,0x7e,0x74,0x20,0x39,0xbf,0x47,0x0a,0x9e,0xb2,0x43,0x89,0xc1,0x2c,0x7c,0xc6,0x95,0xeb,0x14,0x1e,0x66,0xf8,0x62,0xff,0x3e,0x22,0x92,0xdb,0x0d,0x10,0xe3,0x71,0x5a,0xa8,0xd9,0xf1,0xc1,0x8c,0xbe,0x0c,0x8f,0xae,0xfc,0x1a,0x98,0x16,0x2f,0x3e,0xaa,0xe7,0x13,0x56,0xf4,0x15,0xbf,0x12,0xca,0x2c,0x3e,0x8e,0x64,0x41,0x06,0x27,0x92,0x1e,0x57,0x9f,0xd6,0xa7,0x47,0x93,0xee,0x29,0x0b,0x40,0x2e,0xc3,0x1c,0x17,0xf7,0x36,0xf7,0x19,0xff,0x08,0x9d,0x1f,0x43,0x11,0x84,0x52,0xe8,0xf5,0x83,0x3b,0x36,0xc1,0x87,0xe1,0xe0,0x93,0x32,0x06,0x10,0xa7,0xf0,0xa2,0xff,0x0e,0x41,0x3a,0xe4,0xc4,0xc9,0xe1,0x84,0x3c,0xc5,0x9d,0x39,0xa1,0x93,0xcf,0x1d,0x8b,0x82};

constexpr unsigned char LeafEcKeyDer[] = {0x30,0x77,0x02,0x01,0x01,0x04,0x20,0x1a,0xaa,0xce,0x24,0x6c,0x94,0xb1,0x91,0x49,0xba,0x64,0xd4,0x07,0xfb,0x5f,0x13,0xe7,0x19,0xe9,0xd2,0x6d,0xb1,0xea,0x47,0xa3,0xf5,0x7c,0x25,0x7e,0xae,0x02,0xb5,0xa0,0x0a,0x06,0x08,0x2a,0x86,0x48,0xce,0x3d,0x03,0x01,0x07,0xa1,0x44,0x03,0x42,0x00,0x04,0xd3,0x4c,0x9d,0xbb,0xb6,0xe3,0xad,0x8f,0x68,0xeb,0x8e,0xdc,0x26,0xcf,0x3a,0x15,0x27,0x11,0xe2,0x83,0x26,0x89,0x8b,0xd8,0x0c,0x81,0x62,0x0d,0xc0,0xc4,0x18,0x51,0x0e,0x57,0x5c,0x37,0xd2,0xb4,0x26,0xa0,0xb8,0xea,0x0d,0x34,0x3a,0xdc,0xab,0x42,0xec,0x52,0xfd,0x56,0xde,0x5b,0x94,0x60,0x60,0xda,0x2e,0x2b,0x29,0x77,0x08,0x46};

constexpr unsigned char CaCrlDer[] = {0x30,0x82,0x01,0x9d,0x30,0x81,0x86,0x02,0x01,0x01,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x30,0x2d,0x31,0x15,0x30,0x13,0x06,0x03,0x55,0x04,0x03,0x0c,0x0c,0x54,0x65,0x73,0x74,0x20,0x52,0x6f,0x6f,0x74,0x20,0x43,0x41,0x31,0x14,0x30,0x12,0x06,0x03,0x55,0x04,0x0a,0x0c,0x0b,0x41,0x6e,0x79,0x50,0x53,0x35,0x20,0x54,0x65,0x73,0x74,0x17,0x0d,0x32,0x36,0x31,0x32,0x31,0x32,0x30,0x31,0x33,0x35,0x31,0x36,0x5a,0x17,0x0d,0x33,0x36,0x31,0x32,0x30,0x39,0x30,0x31,0x33,0x35,0x31,0x36,0x5a,0x30,0x15,0x30,0x13,0x02,0x02,0x10,0x01,0x17,0x0d,0x32,0x36,0x30,0x31,0x30,0x31,0x30,0x30,0x30,0x30,0x30,0x30,0x5a,0xa0,0x0e,0x30,0x0c,0x30,0x0a,0x06,0x03,0x55,0x1d,0x14,0x04,0x03,0x02,0x01,0x01,0x30,0x0d,0x06,0x09,0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x01,0x0b,0x05,0x00,0x03,0x82,0x01,0x01,0x00,0x56,0xce,0x63,0xc6,0xb6,0x13,0x84,0xa8,0x76,0x65,0x19,0x90,0x37,0x1e,0x3b,0x8e,0xea,0x59,0x9a,0xfb,0x84,0x1a,0xe2,0x83,0x76,0xbd,0x79,0xcd,0x9a,0x72,0x10,0xc3,0x2b,0xfa,0x3e,0x72,0x56,0xb1,0xe9,0xa0,0x82,0x0d,0xc7,0xbb,0xbe,0xb0,0xec,0xff,0x45,0x59,0xe6,0x61,0x90,0x96,0x6b,0xe0,0x16,0xdc,0x8d,0x45,0xdc,0x12,0x27,0x61,0x91,0xb4,0x07,0x2b,0x9f,0x53,0x17,0x1d,0x6a,0x82,0x2b,0xed,0x2d,0xd8,0x11,0x3a,0xc4,0x77,0x19,0xeb,0x15,0xf4,0xf2,0xaf,0x29,0x2a,0xd2,0x73,0x97,0x84,0xfe,0x0d,0x8e,0x58,0x2d,0xaf,0x28,0xfe,0xd3,0x8b,0x1c,0xe2,0xc7,0x39,0x3d,0x52,0xc9,0x5c,0xac,0x9d,0xaa,0x19,0x61,0x61,0xe3,0x95,0x72,0x76,0x90,0x67,0xf4,0xb5,0x17,0xe8,0xf4,0xc9,0xcf,0x8b,0x19,0x1f,0x8b,0xf4,0x60,0x97,0xb8,0xf0,0x14,0x7d,0x1a,0x74,0x5f,0x2f,0x21,0xc8,0xfa,0xe0,0x7e,0xc7,0x8c,0x99,0xe6,0x7b,0xa8,0xed,0x73,0xe6,0xf9,0xc4,0x02,0x92,0x27,0xcb,0x2b,0x3e,0x0e,0xae,0x6b,0xd6,0xb3,0xd0,0xc2,0xf8,0x7a,0x48,0xd1,0x63,0xf3,0x49,0x7b,0x67,0x90,0xef,0xbf,0x85,0xdc,0x2b,0x13,0xcb,0xdb,0x4e,0x37,0x74,0x55,0x2a,0xf9,0x4e,0x3a,0x50,0xe1,0x1f,0x41,0xe2,0x34,0xbc,0x72,0xf2,0x83,0x6a,0x4b,0x94,0xf2,0xbd,0xbc,0x73,0x51,0xc5,0x4b,0x15,0xae,0x2c,0xc7,0x85,0xd8,0x77,0xb8,0xfc,0x2c,0x20,0x18,0xf2,0x3b,0xfd,0xc2,0x54,0x7e,0x27,0x5e,0xfe,0x83,0x18,0x0a,0x31,0x2a,0x33,0xf9,0x53,0x74,0xc9,0xf9,0x19,0xbf,0xe1};

struct BasicConstraintsView {
    int ca;
    Asn1String* pathlen;
};

struct AuthorityKeyIdView {
    Asn1String* keyid;
    LibreSslStack* issuer;
    Asn1String* serial;
};

struct TempDir {
    std::filesystem::path dir;
    std::string aliasPrefix;

    TempDir() {
        dir = std::filesystem::temp_directory_path() / ("anyps5_x509_test_" + std::to_string(std::rand()));
        std::filesystem::create_directories(dir);
        aliasPrefix = "/x509test";
        AddPathAlias_nid_no_patch(aliasPrefix.c_str(), dir.string().c_str());
    }

    ~TempDir() {
        RemovePathAlias_nid_no_patch(aliasPrefix.c_str());
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }

    std::string WriteText(const char* name, const std::string& content) const {
        std::ofstream out(dir / name, std::ios::binary);
        Require(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        Require(out.good());
        return aliasPrefix + "/" + name;
    }

    std::string WriteBytes(const char* name, const unsigned char* data, std::size_t size) const {
        std::ofstream out(dir / name, std::ios::binary);
        Require(out.is_open());
        out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        Require(out.good());
        return aliasPrefix + "/" + name;
    }
};

LibreSslX509* ParsePemCert(const char* pem) {
    LibreSsl::Bio* bio = BIO_new_mem_buf_nid_postfix(pem, -1);
    Require(bio != nullptr);
    LibreSslX509* cert = PEM_read_bio_X509_nid_postfix(bio, nullptr, nullptr, nullptr);
    BIO_free_nid_postfix(bio);
    Require(cert != nullptr);
    return cert;
}

void* ParsePemKey(const char* pem) {
    LibreSsl::Bio* bio = BIO_new_mem_buf_nid_postfix(pem, -1);
    Require(bio != nullptr);
    void* pkey = PEM_read_bio_PrivateKey_nid_postfix(bio, nullptr, nullptr, nullptr);
    BIO_free_nid_postfix(bio);
    Require(pkey != nullptr);
    return pkey;
}

int APS5_VABI OverrideVerifyCallback(int, LibreSslX509StoreContext*) {
    return 1;
}

void TestEcPrivateKeyAndEvp() {
    Require(EC_KEY_get0_private_key_nid_postfix(nullptr) == nullptr);
    Require(EC_KEY_set_private_key_nid_postfix(nullptr, nullptr) == 0);

    EcKey* ec = EC_KEY_new_by_curve_name_nid_postfix(415);
    Require(ec != nullptr);
    Require(EC_KEY_get0_private_key_nid_postfix(ec) == nullptr);

    Bignum* scalar = BN_new_nid_postfix();
    Require(scalar != nullptr);
    Require(BN_set_word_nid_postfix(scalar, 0x12345678ULL) == 1);
    Require(EC_KEY_set_private_key_nid_postfix(ec, scalar) == 1);

    const Bignum* fetched = EC_KEY_get0_private_key_nid_postfix(ec);
    Require(fetched != nullptr);
    std::array<unsigned char, 16> a{};
    std::array<unsigned char, 16> b{};
    const int lenA = BN_bn2bin_nid_postfix(scalar, a.data());
    const int lenB = BN_bn2bin_nid_postfix(fetched, b.data());
    Require(lenA == lenB && lenA > 0 && std::memcmp(a.data(), b.data(), static_cast<std::size_t>(lenA)) == 0);

    Require(EC_KEY_generate_key_nid_postfix(ec) == 1);
    const Bignum* regenerated = EC_KEY_get0_private_key_nid_postfix(ec);
    Require(regenerated != nullptr);
    std::array<unsigned char, 64> regenBuf{};
    const int regenLen = BN_bn2bin_nid_postfix(regenerated, regenBuf.data());
    Require(regenLen > 0 && (regenLen != lenA || std::memcmp(a.data(), regenBuf.data(), static_cast<std::size_t>(lenA)) != 0));

    Require(EC_KEY_set_private_key_nid_postfix(ec, nullptr) == 1);
    Require(EC_KEY_get0_private_key_nid_postfix(ec) == nullptr);
    BN_free_nid_postfix(scalar);
    EC_KEY_free_nid_postfix(ec);

    LibreSslX509* ecCert = ParsePemCert(LeafEcCertPem);
    void* ecPkey = X509_get_pubkey_nid_postfix(ecCert);
    Require(ecPkey != nullptr);
    EcKey* extractedEc = EVP_PKEY_get1_EC_KEY_nid_postfix(ecPkey);
    Require(extractedEc != nullptr);
    void* ecTargetPkey = EVP_PKEY_new_nid_postfix();
    Require(ecTargetPkey != nullptr);
    EcKey* targetEc = EC_KEY_new_by_curve_name_nid_postfix(415);
    Require(targetEc != nullptr);
    Require(LibreSslPkeySet1EcKey_nid_no_patch(ecTargetPkey, targetEc) == 1);
    EC_KEY_free_nid_postfix(targetEc);
    Require(EVP_PKEY_copy_parameters_nid_postfix(ecTargetPkey, ecPkey) == 1);
    EVP_PKEY_free_nid_postfix(ecTargetPkey);
    EC_KEY_free_nid_postfix(extractedEc);
    EVP_PKEY_free_nid_postfix(ecPkey);
    X509_free_nid_postfix(ecCert);

    LibreSslX509* rsaCert = ParsePemCert(LeafRsaCertPem);
    void* rsaPkey = X509_get_pubkey_nid_postfix(rsaCert);
    Require(rsaPkey != nullptr);
    ERR_clear_error_nid_postfix();
    Require(EVP_PKEY_get1_EC_KEY_nid_postfix(rsaPkey) == nullptr);
    Require(ERR_get_error_nid_postfix() != 0);
    EVP_PKEY_free_nid_postfix(rsaPkey);
    X509_free_nid_postfix(rsaCert);
}

void TestD2iX509PubkeyAndPem() {
    const unsigned char* cursor = LeafRsaCertDer;
    LibreSslX509* cert = d2i_X509_nid_postfix(nullptr, &cursor, static_cast<std::int64_t>(sizeof(LeafRsaCertDer)));
    Require(cert != nullptr);
    Require(cursor == LeafRsaCertDer + sizeof(LeafRsaCertDer));

    LibreSslX509* replaced = cert;
    const unsigned char* cursor2 = LeafRsaCertDer;
    LibreSslX509* cert2 = d2i_X509_nid_postfix(&replaced, &cursor2, static_cast<std::int64_t>(sizeof(LeafRsaCertDer)));
    Require(cert2 != nullptr && cert2 == replaced);

    const unsigned char badDer[] = {0x30, 0x02, 0x01, 0x02};
    const unsigned char* badCursor = badDer;
    ERR_clear_error_nid_postfix();
    Require(d2i_X509_nid_postfix(nullptr, &badCursor, sizeof(badDer)) == nullptr);
    Require(ERR_get_error_nid_postfix() != 0);

    void* pkey1 = X509_get_pubkey_nid_postfix(cert2);
    void* pkey2 = X509_get_pubkey_nid_postfix(cert2);
    Require(pkey1 != nullptr && pkey1 == pkey2);
    LibreSslRsa* rsa = EVP_PKEY_get1_RSA_nid_postfix(pkey1);
    Require(rsa != nullptr);
    RSA_free_nid_postfix(rsa);
    EVP_PKEY_free_nid_postfix(pkey1);
    EVP_PKEY_free_nid_postfix(pkey2);

    const auto* certInfo = static_cast<const LibreSslX509CertInfo*>(cert2->certificateInfo);
    Require(certInfo != nullptr && certInfo->key != nullptr);
    const int spkiLen = i2d_X509_PUBKEY_nid_postfix(certInfo->key, nullptr);
    Require(spkiLen > 0);
    unsigned char* allocBuf = nullptr;
    Require(i2d_X509_PUBKEY_nid_postfix(certInfo->key, &allocBuf) == spkiLen);
    Require(allocBuf != nullptr);
    std::vector<unsigned char> fixedBuf(static_cast<std::size_t>(spkiLen));
    unsigned char* writePtr = fixedBuf.data();
    Require(i2d_X509_PUBKEY_nid_postfix(certInfo->key, &writePtr) == spkiLen);
    Require(writePtr == fixedBuf.data() + spkiLen);
    Require(std::memcmp(allocBuf, fixedBuf.data(), static_cast<std::size_t>(spkiLen)) == 0);
    free_nid_postfix(allocBuf);

    LibreSsl::Bio* memBio = BIO_new_nid_postfix(BIO_s_mem_nid_postfix());
    Require(memBio != nullptr);
    Require(PEM_write_bio_X509_nid_postfix(memBio, cert2) == 1);
    LibreSslX509* roundTrip = PEM_read_bio_X509_nid_postfix(memBio, nullptr, nullptr, nullptr);
    Require(roundTrip != nullptr);
    BIO_free_nid_postfix(memBio);
    X509_free_nid_postfix(roundTrip);
    X509_free_nid_postfix(cert2);
    X509_free_nid_postfix(nullptr);

    const std::string bundle = std::string(CaCertPem) + LeafRsaCertPem + CaCrlPem + LeafRsaKeyPem;
    LibreSsl::Bio* infoBio = BIO_new_mem_buf_nid_postfix(bundle.data(), static_cast<int>(bundle.size()));
    Require(infoBio != nullptr);
    LibreSslStack* infos = PEM_X509_INFO_read_bio_nid_postfix(infoBio, nullptr, nullptr, nullptr);
    BIO_free_nid_postfix(infoBio);
    Require(infos != nullptr && sk_num_nid_postfix(infos) == 2);
    int certCount = 0;
    int crlCount = 0;
    int keyCount = 0;
    for (int i = 0; i < sk_num_nid_postfix(infos); ++i) {
        auto* info = static_cast<LibreSslX509Info*>(sk_value_nid_postfix(infos, i));
        Require(info != nullptr);
        if (info->x509) ++certCount;
        if (info->crl) ++crlCount;
        if (info->xPkey) {
            auto* xp = static_cast<LibreSslX509Pkey*>(info->xPkey);
            Require(xp->decPkey != nullptr);
            ++keyCount;
        }
    }
    auto* combinedInfo = static_cast<LibreSslX509Info*>(sk_value_nid_postfix(infos, 1));
    Require(combinedInfo != nullptr && combinedInfo->x509 != nullptr && combinedInfo->crl != nullptr && combinedInfo->xPkey != nullptr);
    Require(certCount == 2 && crlCount == 1 && keyCount == 1);
    sk_pop_free_nid_postfix(infos, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
    X509_INFO_free_nid_postfix(nullptr);

    const std::string encryptedKeyBundle = std::string(CaCertPem) +
        "-----BEGIN RSA PRIVATE KEY-----\nProc-Type: 4,ENCRYPTED\nDEK-Info: AES-128-CBC,00112233445566778899AABBCCDDEEFF\n\nAAAA\n-----END RSA PRIVATE KEY-----\n";
    LibreSsl::Bio* encKeyBio = BIO_new_mem_buf_nid_postfix(encryptedKeyBundle.data(), static_cast<int>(encryptedKeyBundle.size()));
    Require(encKeyBio != nullptr);
    bool encKeyThrew = false;
    try {
        PEM_X509_INFO_read_bio_nid_postfix(encKeyBio, nullptr, nullptr, nullptr);
    } catch (const std::runtime_error&) {
        encKeyThrew = true;
    }
    BIO_free_nid_postfix(encKeyBio);
    Require(encKeyThrew);

    const std::string truncatedBundle = std::string(CaCertPem) + "-----BEGIN CERTIFICATE-----\nAAAA\n";
    LibreSsl::Bio* truncBio = BIO_new_mem_buf_nid_postfix(truncatedBundle.data(), static_cast<int>(truncatedBundle.size()));
    Require(truncBio != nullptr);
    Require(PEM_X509_INFO_read_bio_nid_postfix(truncBio, nullptr, nullptr, nullptr) == nullptr);
    BIO_free_nid_postfix(truncBio);

    const auto encodeB64 = [](const std::vector<unsigned char>& bytes) {
        static constexpr char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        std::size_t col = 0;
        for (std::size_t i = 0; i < bytes.size(); i += 3) {
            const std::uint32_t b0 = bytes[i];
            const std::uint32_t b1 = (i + 1 < bytes.size()) ? bytes[i + 1] : 0;
            const std::uint32_t b2 = (i + 2 < bytes.size()) ? bytes[i + 2] : 0;
            const std::uint32_t v = (b0 << 16) | (b1 << 8) | b2;
            out.push_back(T[(v >> 18) & 63]);
            out.push_back(T[(v >> 12) & 63]);
            out.push_back(i + 1 < bytes.size() ? T[(v >> 6) & 63] : '=');
            out.push_back(i + 2 < bytes.size() ? T[v & 63] : '=');
            col += 4;
            if (col == 64 && i + 3 < bytes.size()) {
                out.push_back('\n');
                col = 0;
            }
        }
        return out;
    };
    std::vector<unsigned char> malformedAuxDer(LeafRsaCertDer, LeafRsaCertDer + sizeof(LeafRsaCertDer));
    malformedAuxDer.push_back(0x30);
    malformedAuxDer.push_back(0x05);
    malformedAuxDer.push_back(0xff);
    const std::string malformedTrusted = "-----BEGIN TRUSTED CERTIFICATE-----\n" + encodeB64(malformedAuxDer) + "\n-----END TRUSTED CERTIFICATE-----\n";
    LibreSsl::Bio* badAuxBio = BIO_new_mem_buf_nid_postfix(malformedTrusted.data(), static_cast<int>(malformedTrusted.size()));
    Require(badAuxBio != nullptr);
    ERR_clear_error_nid_postfix();
    Require(PEM_read_bio_X509_AUX_nid_postfix(badAuxBio, nullptr, nullptr, nullptr) == nullptr);
    Require(ERR_get_error_nid_postfix() != 0);
    BIO_free_nid_postfix(badAuxBio);

    std::vector<unsigned char> emptyAlgAuxDer(LeafRsaCertDer, LeafRsaCertDer + sizeof(LeafRsaCertDer));
    emptyAlgAuxDer.push_back(0x30);
    emptyAlgAuxDer.push_back(0x04);
    emptyAlgAuxDer.push_back(0xa1);
    emptyAlgAuxDer.push_back(0x02);
    emptyAlgAuxDer.push_back(0x30);
    emptyAlgAuxDer.push_back(0x00);
    const std::string emptyAlgTrusted = "-----BEGIN TRUSTED CERTIFICATE-----\n" + encodeB64(emptyAlgAuxDer) + "\n-----END TRUSTED CERTIFICATE-----\n";
    LibreSsl::Bio* emptyAlgBio = BIO_new_mem_buf_nid_postfix(emptyAlgTrusted.data(), static_cast<int>(emptyAlgTrusted.size()));
    Require(emptyAlgBio != nullptr);
    ERR_clear_error_nid_postfix();
    Require(PEM_read_bio_X509_AUX_nid_postfix(emptyAlgBio, nullptr, nullptr, nullptr) == nullptr);
    Require(ERR_get_error_nid_postfix() != 0);
    BIO_free_nid_postfix(emptyAlgBio);

    std::vector<unsigned char> validAuxDer(LeafRsaCertDer, LeafRsaCertDer + sizeof(LeafRsaCertDer));
    validAuxDer.push_back(0x30);
    validAuxDer.push_back(0x04);
    validAuxDer.push_back(0x0c);
    validAuxDer.push_back(0x02);
    validAuxDer.push_back('o');
    validAuxDer.push_back('k');
    const std::string validTrusted = "-----BEGIN TRUSTED CERTIFICATE-----\n" + encodeB64(validAuxDer) + "\n-----END TRUSTED CERTIFICATE-----\n";
    LibreSsl::Bio* validAuxBio = BIO_new_mem_buf_nid_postfix(validTrusted.data(), static_cast<int>(validTrusted.size()));
    Require(validAuxBio != nullptr);
    bool auxNotImpl = false;
    try {
        PEM_read_bio_X509_AUX_nid_postfix(validAuxBio, nullptr, nullptr, nullptr);
    } catch (const std::exception&) {
        auxNotImpl = true;
    }
    Require(auxNotImpl);
    BIO_free_nid_postfix(validAuxBio);
}

void TestX509ExtensionsAndIssued() {
    LibreSslX509* ca = ParsePemCert(CaCertPem);
    LibreSslX509* leafRsa = ParsePemCert(LeafRsaCertPem);
    LibreSslX509* leafEc = ParsePemCert(LeafEcCertPem);

    Require(X509_check_issued_nid_postfix(ca, ca) == 0);
    Require(X509_check_issued_nid_postfix(ca, leafRsa) == 0);
    Require(X509_check_issued_nid_postfix(ca, leafEc) == 0);
    Require(X509_check_issued_nid_postfix(leafRsa, ca) != 0);

    int critical = -99;
    int idx = -1;
    auto* san = static_cast<LibreSslStack*>(X509_get_ext_d2i_nid_postfix(leafRsa, 85, &critical, &idx));
    Require(san != nullptr && critical == 0 && idx >= 0 && sk_num_nid_postfix(san) == 3);
    auto* gn0 = static_cast<LibreSslGeneralName*>(sk_value_nid_postfix(san, 0));
    auto* gn2 = static_cast<LibreSslGeneralName*>(sk_value_nid_postfix(san, 2));
    Require(gn0 != nullptr && gn0->type == 2);
    Require(gn2 != nullptr && gn2->type == 7);
    auto* dns0 = static_cast<Asn1String*>(gn0->value);
    Require(dns0 != nullptr && dns0->length == 12 && std::memcmp(dns0->data, "example.test", 12) == 0);
    GENERAL_NAMES_free_nid_postfix(san);

    critical = -99;
    auto* bcCa = static_cast<BasicConstraintsView*>(X509_get_ext_d2i_nid_postfix(ca, 87, &critical, nullptr));
    Require(bcCa != nullptr && critical == 1 && bcCa->ca != 0 && bcCa->pathlen != nullptr);
    free_nid_postfix(bcCa->pathlen->data);
    free_nid_postfix(bcCa->pathlen);
    free_nid_postfix(bcCa);

    auto* bcLeaf = static_cast<BasicConstraintsView*>(X509_get_ext_d2i_nid_postfix(leafRsa, 87, &critical, nullptr));
    Require(bcLeaf != nullptr && critical == 1 && bcLeaf->ca == 0);
    free_nid_postfix(bcLeaf);

    auto* ku = static_cast<Asn1String*>(X509_get_ext_d2i_nid_postfix(leafRsa, 83, &critical, nullptr));
    Require(ku != nullptr && critical == 1 && ku->length > 0);
    free_nid_postfix(ku->data);
    free_nid_postfix(ku);

    auto* eku = static_cast<LibreSslStack*>(X509_get_ext_d2i_nid_postfix(leafRsa, 126, &critical, nullptr));
    Require(eku != nullptr && sk_num_nid_postfix(eku) == 2);
    for (int i = 0; i < sk_num_nid_postfix(eku); ++i)
        LibreSslAsn1ObjectFree_nid_no_patch(static_cast<LibreSslAsn1Object*>(sk_value_nid_postfix(eku, i)));
    free_nid_postfix(eku->data);
    free_nid_postfix(eku);

    auto* caSkid = static_cast<Asn1String*>(X509_get_ext_d2i_nid_postfix(ca, 82, nullptr, nullptr));
    auto* leafAkid = static_cast<AuthorityKeyIdView*>(X509_get_ext_d2i_nid_postfix(leafRsa, 90, nullptr, nullptr));
    Require(caSkid != nullptr && leafAkid != nullptr && leafAkid->keyid != nullptr);
    Require(caSkid->length == leafAkid->keyid->length &&
            std::memcmp(caSkid->data, leafAkid->keyid->data, static_cast<std::size_t>(caSkid->length)) == 0);
    free_nid_postfix(caSkid->data);
    free_nid_postfix(caSkid);
    free_nid_postfix(leafAkid->keyid->data);
    free_nid_postfix(leafAkid->keyid);
    GENERAL_NAMES_free_nid_postfix(leafAkid->issuer);
    if (leafAkid->serial) {
        free_nid_postfix(leafAkid->serial->data);
        free_nid_postfix(leafAkid->serial);
    }
    free_nid_postfix(leafAkid);

    critical = 5;
    idx = 0;
    Require(X509_get_ext_d2i_nid_postfix(leafRsa, 9999, &critical, &idx) == nullptr);
    Require(critical == -1 && idx == -1);

    X509_free_nid_postfix(ca);
    X509_free_nid_postfix(leafRsa);
    X509_free_nid_postfix(leafEc);
}

void FreeStoreCtxChain(LibreSslX509StoreContext& ctx) {
    if (ctx.chain) {
        sk_pop_free_nid_postfix(static_cast<LibreSslStack*>(ctx.chain), reinterpret_cast<StackElementFree>(X509_free_nid_postfix));
        ctx.chain = nullptr;
    }
}

void TestX509StoreCrlAndVerifyCert(const TempDir& tmp) {
    LibreSslX509* ca = ParsePemCert(CaCertPem);
    LibreSslX509* leafRsa = ParsePemCert(LeafRsaCertPem);
    LibreSslX509* leafEc = ParsePemCert(LeafEcCertPem);

    LibreSslX509Store* emptyStore = X509_STORE_new_nid_postfix();
    Require(emptyStore != nullptr);
    {
        LibreSslX509StoreContext ctx {};
        ctx.store = emptyStore;
        ctx.cert = leafRsa;
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 20);
        ctx.callbacks[2] = reinterpret_cast<void*>(OverrideVerifyCallback);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        FreeStoreCtxChain(ctx);
    }
    X509_STORE_free_nid_postfix(emptyStore);

    LibreSslX509Store* store = X509_STORE_new_nid_postfix();
    Require(store != nullptr);
    Require(X509_STORE_add_cert_nid_postfix(store, ca) == 1);

    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafRsa;
        auto* extraStack = static_cast<LibreSslStack*>(calloc_nid_postfix(1, sizeof(LibreSslStack)));
        extraStack->data = static_cast<char**>(calloc_nid_postfix(4, sizeof(char*)));
        extraStack->numAlloc = 4;
        extraStack->num = 1;
        extraStack->data[0] = reinterpret_cast<char*>(leafEc);
        ctx.untrusted = extraStack;

        static int cbDepths[4];
        static void* cbCerts[4];
        static int cbCount = 0;
        cbCount = 0;
        const auto recordCb = +[](int ok, LibreSslX509StoreContext* verifyCtx) APS5_VABI -> int {
            if (cbCount < 4) {
                cbDepths[cbCount] = X509_STORE_CTX_get_error_depth_nid_postfix(verifyCtx);
                cbCerts[cbCount] = X509_STORE_CTX_get_current_cert_nid_postfix(verifyCtx);
                ++cbCount;
            }
            return ok;
        };
        ctx.callbacks[2] = reinterpret_cast<void*>(recordCb);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 0);
        auto* verifiedChain = static_cast<LibreSslStack*>(X509_STORE_CTX_get_chain_nid_postfix(&ctx));
        Require(verifiedChain != nullptr && sk_num_nid_postfix(verifiedChain) == 2);
        Require(sk_value_nid_postfix(verifiedChain, 0) == leafRsa);
        Require(sk_value_nid_postfix(verifiedChain, 1) == ca);
        Require(cbCount == 2 && cbDepths[0] == 1 && cbCerts[0] == ca && cbDepths[1] == 0 && cbCerts[1] == leafRsa);
        free_nid_postfix(extraStack->data);
        free_nid_postfix(extraStack);
        FreeStoreCtxChain(ctx);
    }

    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafRsa;
        ctx.param = store->param;
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, "example.test", 12) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, "sub.example.test", 16) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, 0x2);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 62);
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, "example.test", 12) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        ctx.cert = leafEc;
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, "ec.example.test", 15) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 62);
        X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, 0x1 | 0x2);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, 0x1 | 0x2 | 0x20);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 62);
        ctx.cert = leafRsa;
        X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, 0);
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, "wrong.test", 10) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 62);
        Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, nullptr, 0) == 1);

        Require(X509_VERIFY_PARAM_set1_ip_asc_nid_postfix(store->param, "127.0.0.1") == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        Require(X509_VERIFY_PARAM_set1_ip_asc_nid_postfix(store->param, "10.0.0.1") == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 64);
        free_nid_postfix(store->param->id->ip);
        store->param->id->ip = nullptr;
        store->param->id->ipLength = 0;
        FreeStoreCtxChain(ctx);
    }

    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafRsa;
        ctx.param = store->param;
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 3);
        store->param->flags = 0;
        FreeStoreCtxChain(ctx);
    }

    const std::string crlPemPath = tmp.WriteText("ca.crl", CaCrlPem);
    LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
    Require(lookup != nullptr);
    Require(X509_load_crl_file_nid_postfix(lookup, crlPemPath.c_str(), 1) == 1);

    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafRsa;
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        FreeStoreCtxChain(ctx);
    }

    Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafRsa;
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 23);
        FreeStoreCtxChain(ctx);
    }

    {
        LibreSslX509StoreContext ctx {};
        ctx.store = store;
        ctx.cert = leafEc;
        Require(X509_verify_cert_nid_postfix(&ctx) == 1);
        FreeStoreCtxChain(ctx);
    }
    X509_STORE_free_nid_postfix(store);

    LibreSslX509Store* derStore = X509_STORE_new_nid_postfix();
    const std::string crlDerPath = tmp.WriteBytes("ca.crl.der", CaCrlDer, sizeof(CaCrlDer));
    LibreSslX509Lookup* derLookup = X509_STORE_add_lookup_nid_postfix(derStore, X509_LOOKUP_file_nid_postfix());
    Require(X509_load_crl_file_nid_postfix(derLookup, crlDerPath.c_str(), 2) == 1);
    LibreSslX509Crl* directCrl = LibreSslD2iX509Crl_nid_no_patch(CaCrlDer, sizeof(CaCrlDer));
    Require(directCrl != nullptr);
    Require(X509_STORE_add_crl_nid_postfix(derStore, directCrl) == 0);
    LibreSslX509CrlFree_nid_no_patch(directCrl);
    X509_STORE_free_nid_postfix(derStore);

    X509_free_nid_postfix(ca);
    X509_free_nid_postfix(leafRsa);
    X509_free_nid_postfix(leafEc);
}

void TestSslCtxAndSslCertAndKey(const TempDir& tmp) {
    LibreSslCtx* ctx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
    Require(ctx != nullptr);

    LibreSslX509* rsaCert = ParsePemCert(LeafRsaCertPem);
    void* rsaKey = ParsePemKey(LeafRsaKeyPem);
    void* caKey = ParsePemKey(CaKeyPem);

    Require(SSL_CTX_use_certificate_nid_postfix(ctx, rsaCert) == 1);
    Require(SSL_CTX_use_PrivateKey_nid_postfix(ctx, rsaKey) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    ERR_clear_error_nid_postfix();
    Require(SSL_CTX_use_PrivateKey_nid_postfix(ctx, caKey) == 0);
    Require(ERR_get_error_nid_postfix() != 0);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 0);
    Require(SSL_CTX_use_certificate_nid_postfix(ctx, rsaCert) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    LibreSslCtx* mismatchCtx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
    Require(mismatchCtx != nullptr);
    Require(SSL_CTX_use_PrivateKey_nid_postfix(mismatchCtx, caKey) == 1);
    Require(SSL_CTX_use_certificate_nid_postfix(mismatchCtx, rsaCert) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(mismatchCtx) == 0);
    SSL_CTX_free_nid_postfix(mismatchCtx);

    Require(SSL_CTX_add_client_CA_nid_postfix(ctx, rsaCert) == 1);
    Require(ctx->internal != nullptr && ctx->internal->clientCa != nullptr &&
            sk_num_nid_postfix(static_cast<LibreSslStack*>(ctx->internal->clientCa)) == 1);

    LibreSslX509Store* customStore = X509_STORE_new_nid_postfix();
    SSL_CTX_set_cert_store_nid_postfix(ctx, customStore);
    Require(SSL_CTX_get_cert_store_nid_postfix(ctx) == customStore);

    Require(SSL_CTX_load_verify_mem_nid_postfix(ctx, const_cast<char*>(CaCertPem), static_cast<int>(std::strlen(CaCertPem))) == 1);

    const std::string caPath = tmp.WriteText("ca.pem", CaCertPem);
    Require(SSL_CTX_load_verify_locations_nid_postfix(ctx, caPath.c_str(), nullptr) == 1);
    Require(SSL_CTX_load_verify_locations_nid_postfix(ctx, nullptr, tmp.aliasPrefix.c_str()) == 1);
    Require(SSL_CTX_load_verify_locations_nid_postfix(ctx, nullptr, "/nonexistent_guest_capath") == 0);

    {
        LibreSslCtx* caPathCtx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
        Require(caPathCtx != nullptr);
        const std::string caPathDir = tmp.aliasPrefix + "/capath_sel";
        std::filesystem::create_directories(tmp.dir / "capath_sel");
        tmp.WriteText("capath_sel/unindexed.pem", LeafRsaCertPem);
        tmp.WriteText("capath_sel/00000000.0", LeafRsaCertPem);
        tmp.WriteText("capath_sel/a11a89c0.0", CaCertPem);
        Require(SSL_CTX_load_verify_locations_nid_postfix(caPathCtx, nullptr, caPathDir.c_str()) == 1);
        auto* selStore = static_cast<LibreSslX509Store*>(SSL_CTX_get_cert_store_nid_postfix(caPathCtx));
        Require(selStore != nullptr && selStore->objects != nullptr);
        auto* objects = static_cast<LibreSslStack*>(selStore->objects);
        Require(sk_num_nid_postfix(objects) == 1);
        auto* loadedObj = reinterpret_cast<LibreSslX509Object*>(objects->data[0]);
        Require(loadedObj != nullptr && loadedObj->type == LibreSslX509LookupX509 && loadedObj->data != nullptr);
        LibreSsl::Bio* outBio = BIO_new_nid_postfix(BIO_s_mem_nid_postfix());
        Require(outBio != nullptr);
        Require(PEM_write_bio_X509_nid_postfix(outBio, static_cast<LibreSslX509*>(loadedObj->data)) == 1);
        char* pemData = nullptr;
        const std::int64_t pemLen = BIO_ctrl_nid_postfix(outBio, 3, 0, &pemData);
        Require(pemLen > 0 && pemData != nullptr);
        Require(std::string(pemData, static_cast<std::size_t>(pemLen)) == CaCertPem);
        BIO_free_nid_postfix(outBio);
        SSL_CTX_free_nid_postfix(caPathCtx);

        LibreSslCtx* wrongHashCtx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
        Require(wrongHashCtx != nullptr);
        const std::string wrongHashDir = tmp.aliasPrefix + "/capath_wrong_hash";
        std::filesystem::create_directories(tmp.dir / "capath_wrong_hash");
        tmp.WriteText("capath_wrong_hash/00000000.0", CaCertPem);
        Require(SSL_CTX_load_verify_locations_nid_postfix(wrongHashCtx, nullptr, wrongHashDir.c_str()) == 1);
        auto* wrongStore = static_cast<LibreSslX509Store*>(SSL_CTX_get_cert_store_nid_postfix(wrongHashCtx));
        Require(wrongStore != nullptr && wrongStore->objects != nullptr);
        Require(sk_num_nid_postfix(static_cast<LibreSslStack*>(wrongStore->objects)) == 0);
        SSL_CTX_free_nid_postfix(wrongHashCtx);

        LibreSslCtx* errCtx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
        Require(errCtx != nullptr);
        const std::string errDir = tmp.aliasPrefix + "/capath_err";
        std::filesystem::create_directories(tmp.dir / "capath_err");
        tmp.WriteText("capath_err/00000001.0", "not a pem\n");
        ERR_clear_error_nid_postfix();
        Require(SSL_CTX_load_verify_locations_nid_postfix(errCtx, caPath.c_str(), errDir.c_str()) == 0);
        Require(ERR_peek_error_nid_postfix() != 0);
        auto* errStore = static_cast<LibreSslX509Store*>(SSL_CTX_get_cert_store_nid_postfix(errCtx));
        Require(errStore != nullptr && errStore->objects != nullptr);
        Require(sk_num_nid_postfix(static_cast<LibreSslStack*>(errStore->objects)) == 0);
        SSL_CTX_free_nid_postfix(errCtx);
    }

    const std::string leafPemPath = tmp.WriteText("leaf_rsa.pem", LeafRsaCertPem);
    const std::string leafDerPath = tmp.WriteBytes("leaf_rsa.der", LeafRsaCertDer, sizeof(LeafRsaCertDer));
    const std::string leafKeyPemPath = tmp.WriteText("leaf_rsa.key", LeafRsaKeyPem);
    const std::string leafKeyDerPath = tmp.WriteBytes("leaf_rsa.key.der", LeafRsaKeyDer, sizeof(LeafRsaKeyDer));
    const std::string chainPath = tmp.WriteText("chain.pem", std::string(LeafRsaCertPem) + CaCertPem);

    Require(SSL_CTX_use_certificate_file_nid_postfix(ctx, leafPemPath.c_str(), 1) == 1);
    Require(SSL_CTX_use_PrivateKey_file_nid_postfix(ctx, leafKeyPemPath.c_str(), 1) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    Require(SSL_CTX_use_certificate_file_nid_postfix(ctx, leafDerPath.c_str(), 2) == 1);
    Require(SSL_CTX_use_PrivateKey_file_nid_postfix(ctx, leafKeyDerPath.c_str(), 2) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    Require(SSL_CTX_use_certificate_chain_file_nid_postfix(ctx, chainPath.c_str()) == 1);
    Require(ctx->extraCerts != nullptr && sk_num_nid_postfix(static_cast<LibreSslStack*>(ctx->extraCerts)) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    Require(SSL_CTX_use_certificate_ASN1_nid_postfix(ctx, static_cast<int>(sizeof(LeafRsaCertDer)), LeafRsaCertDer) == 1);
    Require(SSL_CTX_use_PrivateKey_ASN1_nid_postfix(6, ctx, LeafRsaKeyDer, static_cast<std::int64_t>(sizeof(LeafRsaKeyDer))) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    LibreSslX509* ecCert = ParsePemCert(LeafEcCertPem);
    Require(SSL_CTX_use_certificate_nid_postfix(ctx, ecCert) == 1);
    Require(SSL_CTX_use_PrivateKey_ASN1_nid_postfix(408, ctx, LeafEcKeyDer, static_cast<std::int64_t>(sizeof(LeafEcKeyDer))) == 1);
    Require(SSL_CTX_check_private_key_nid_postfix(ctx) == 1);

    LibreSslSsl* ssl = SSL_new_nid_postfix(ctx);
    Require(ssl != nullptr);
    Require(SSL_check_private_key_nid_postfix(ssl) == 1);
    Require(SSL_use_certificate_ASN1_nid_postfix(ssl, LeafRsaCertDer, static_cast<int>(sizeof(LeafRsaCertDer))) == 1);
    Require(SSL_use_PrivateKey_ASN1_nid_postfix(6, ssl, LeafRsaKeyDer, static_cast<std::int64_t>(sizeof(LeafRsaKeyDer))) == 1);
    Require(SSL_check_private_key_nid_postfix(ssl) == 1);

    SSL_free_nid_postfix(ssl);
    SSL_CTX_free_nid_postfix(ctx);
    X509_free_nid_postfix(rsaCert);
    X509_free_nid_postfix(ecCert);
    EVP_PKEY_free_nid_postfix(rsaKey);
    EVP_PKEY_free_nid_postfix(caKey);
}

void TestSslSessionAndPeerCerts() {
    LibreSslCtx* ctx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
    LibreSslSsl* ssl = SSL_new_nid_postfix(ctx);
    Require(ctx != nullptr && ssl != nullptr);

    Require(SSL_get1_session_nid_postfix(ssl) == nullptr);
    Require(SSL_get_peer_certificate_nid_postfix(ssl) == nullptr);
    Require(SSL_get_peer_cert_chain_nid_postfix(ssl) == nullptr);

    auto* session = static_cast<LibreSslSession*>(calloc_nid_postfix(1, sizeof(LibreSslSession)));
    auto* internal = static_cast<LibreSslSessionInternal*>(calloc_nid_postfix(1, sizeof(LibreSslSessionInternal)));
    auto* sessCert = static_cast<LibreSslSessCert*>(calloc_nid_postfix(1, sizeof(LibreSslSessCert)));
    Require(session != nullptr && internal != nullptr && sessCert != nullptr);
    session->references = 1;
    session->internal = internal;
    internal->sessCert = sessCert;

    LibreSslX509* leaf = ParsePemCert(LeafRsaCertPem);
    LibreSslX509* ca = ParsePemCert(CaCertPem);
    session->peer = leaf;
    LibreSslX509UpRef_nid_no_patch(leaf);

    auto* chain = static_cast<LibreSslStack*>(calloc_nid_postfix(1, sizeof(LibreSslStack)));
    chain->data = static_cast<char**>(calloc_nid_postfix(4, sizeof(char*)));
    chain->numAlloc = 4;
    chain->num = 2;
    chain->data[0] = reinterpret_cast<char*>(leaf);
    chain->data[1] = reinterpret_cast<char*>(ca);
    LibreSslX509UpRef_nid_no_patch(leaf);
    LibreSslX509UpRef_nid_no_patch(ca);
    sessCert->certChain = chain;

    bool setSessionNotImpl = false;
    try {
        SSL_set_session_nid_postfix(ssl, session);
    } catch (const std::exception&) {
        setSessionNotImpl = true;
    }
    Require(setSessionNotImpl);

    ssl->session = session;
    session->references = 2;

    auto* gotSession = static_cast<LibreSslSession*>(SSL_get1_session_nid_postfix(ssl));
    Require(gotSession == session && session->references == 3);
    SSL_SESSION_free_nid_postfix(gotSession);
    Require(session->references == 2);

    LibreSslX509* peer = SSL_get_peer_certificate_nid_postfix(ssl);
    Require(peer == leaf);
    X509_free_nid_postfix(peer);

    LibreSslStack* peerChain = SSL_get_peer_cert_chain_nid_postfix(ssl);
    Require(peerChain == chain && sk_num_nid_postfix(peerChain) == 2);

    Require(SSL_set_session_nid_postfix(ssl, nullptr) == 1);
    Require(ssl->session == nullptr && session->references == 1);
    SSL_SESSION_free_nid_postfix(session);

    X509_free_nid_postfix(leaf);
    X509_free_nid_postfix(ca);
    SSL_free_nid_postfix(ssl);
    SSL_CTX_free_nid_postfix(ctx);
}

struct FailingBioState {
    const char* data;
    std::size_t size;
    bool sent;
};

int APS5_VABI FailingBioRead(LibreSsl::Bio* bio, char* out, int outLen) {
    auto* st = static_cast<FailingBioState*>(bio->data);
    if (!st->sent) {
        st->sent = true;
        const std::size_t n = std::min<std::size_t>(static_cast<std::size_t>(outLen), st->size);
        std::memcpy(out, st->data, n);
        return static_cast<int>(n);
    }
    bio->flags = 0;
    return -1;
}

void TestReviewRegressions(TempDir& tmp) {
    LibreSslX509* ca = ParsePemCert(CaCertPem);
    LibreSslX509* leaf = ParsePemCert(LeafRsaCertPem);
    LibreSslX509* inter = ParsePemCert(InterCertPem);
    LibreSslX509* interLeaf = ParsePemCert(InterLeafCertPem);
    LibreSslX509* pwCert = ParsePemCert(PartialWildcardCertPem);
    LibreSslX509* cnCert = ParsePemCert(CnOnlyWildcardCertPem);
    Require(ca && leaf && inter && interLeaf && pwCert && cnCert);

    {
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, ca) == 1);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x80) == 1);
        LibreSslX509StoreContext ctx{};
        ctx.store = store;
        ctx.cert = leaf;
        bool threw = false;
        try {
            X509_verify_cert_nid_postfix(&ctx);
        } catch (const std::exception&) {
            threw = true;
        }
        Require(threw);
        FreeStoreCtxChain(ctx);
        X509_STORE_free_nid_postfix(store);
    }

    {
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, ca) == 1);
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        const std::string selfCrlPath = tmp.WriteText("ca_self_revoked.crl", CaSelfRevokedCrlPem);
        Require(X509_load_crl_file_nid_postfix(lookup, selfCrlPath.c_str(), 1) == 1);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext ctx{};
        ctx.store = store;
        ctx.cert = ca;
        Require(X509_verify_cert_nid_postfix(&ctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 23);
        FreeStoreCtxChain(ctx);
        X509_STORE_free_nid_postfix(store);
    }

    {
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, ca) == 1);
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        const std::string interCrlPath = tmp.WriteText("inter.crl", InterCrlPem);
        const std::string expCrlPath = tmp.WriteText("expired_ca.crl", ExpiredCaCrlPem);
        Require(X509_load_crl_file_nid_postfix(lookup, interCrlPath.c_str(), 1) == 1);
        Require(X509_load_crl_file_nid_postfix(lookup, expCrlPath.c_str(), 1) == 1);

        auto* untrusted = static_cast<LibreSslStack*>(calloc_nid_postfix(1, sizeof(LibreSslStack)));
        untrusted->data = static_cast<char**>(calloc_nid_postfix(2, sizeof(char*)));
        untrusted->numAlloc = 2;
        untrusted->num = 1;
        untrusted->data[0] = reinterpret_cast<char*>(inter);

        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext leafOnlyCtx{};
        leafOnlyCtx.store = store;
        leafOnlyCtx.cert = interLeaf;
        leafOnlyCtx.untrusted = untrusted;
        Require(X509_verify_cert_nid_postfix(&leafOnlyCtx) == 1);
        FreeStoreCtxChain(leafOnlyCtx);

        Require(X509_STORE_set_flags_nid_postfix(store, 0x4 | 0x8) == 1);
        LibreSslX509StoreContext allCtx{};
        allCtx.store = store;
        allCtx.cert = interLeaf;
        allCtx.untrusted = untrusted;
        Require(X509_verify_cert_nid_postfix(&allCtx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&allCtx) == 12);
        FreeStoreCtxChain(allCtx);

        free_nid_postfix(untrusted->data);
        free_nid_postfix(untrusted);
        X509_STORE_free_nid_postfix(store);
    }

    {
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        const std::string mixedPath = tmp.WriteText(
            "mixed_encrypted_key_and_crl.pem",
            std::string("-----BEGIN ENCRYPTED PRIVATE KEY-----\nAAAA\n-----END ENCRYPTED PRIVATE KEY-----\n") + InterCrlPem);
        Require(X509_load_crl_file_nid_postfix(lookup, mixedPath.c_str(), 1) == 1);
        X509_STORE_free_nid_postfix(store);
    }

    {
        FailingBioState st{CaCertPem, std::strlen(CaCertPem), false};
        LibreSsl::BioMethod method{};
        method.read = FailingBioRead;
        LibreSsl::Bio bio{};
        bio.method = &method;
        bio.data = &st;
        bio.initialized = 1;
        Require(PEM_X509_INFO_read_bio_nid_postfix(&bio, nullptr, nullptr, nullptr) == nullptr);
    }

    {
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, ca) == 1);
        auto verifyHost = [&](LibreSslX509* cert, const char* host, std::uint32_t flags, int expectedRet) {
            Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, host, 0) == 1);
            X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, flags);
            LibreSslX509StoreContext ctx{};
            ctx.store = store;
            ctx.cert = cert;
            Require(X509_verify_cert_nid_postfix(&ctx) == expectedRet);
            if (expectedRet == 0) Require(X509_STORE_CTX_get_error_nid_postfix(&ctx) == 62);
            FreeStoreCtxChain(ctx);
        };
        verifyHost(pwCert, "www1.example.test", 0, 1);
        verifyHost(pwCert, "www.example.test", 0, 1);
        verifyHost(pwCert, "www1.example.test", 0x2, 0);
        verifyHost(pwCert, "www1.example.test", 0x4, 0);
        verifyHost(pwCert, "www.example.test", 0x4, 0);
        verifyHost(pwCert, "xn--www.example.test", 0, 0);
        verifyHost(pwCert, "cnonly.example.test", 0, 0);
        verifyHost(pwCert, "cnonly.example.test", 0x1, 1);
        verifyHost(cnCert, "sub.cnonly.example.test", 0, 1);
        verifyHost(cnCert, "sub.cnonly.example.test", 0x20, 0);
        X509_STORE_free_nid_postfix(store);
    }

    {
        std::uint32_t caHash = 0;
        Require(LibreSslX509SubjectHash_nid_no_patch(ca, &caHash));
        LibreSsl::Bio* crlBio = BIO_new_mem_buf_nid_postfix(
            const_cast<char*>(CaCrlPem), static_cast<int>(std::strlen(CaCrlPem)));
        Require(crlBio != nullptr);
        LibreSslStack* infos = PEM_X509_INFO_read_bio_nid_postfix(crlBio, nullptr, nullptr, nullptr);
        Require(infos != nullptr && infos->num == 1);
        auto* info = reinterpret_cast<LibreSslX509Info*>(infos->data[0]);
        Require(info != nullptr && info->crl != nullptr);
        std::uint32_t crlHash = 0;
        Require(LibreSslX509CrlIssuerHash_nid_no_patch(static_cast<const LibreSslX509Crl*>(info->crl), &crlHash));
        Require(crlHash == caHash);
        sk_pop_free_nid_postfix(infos, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
        BIO_free_nid_postfix(crlBio);

        char hashName[16]{};
        std::snprintf(hashName, sizeof(hashName), "%08x", caHash);
        const std::filesystem::path caDir = tmp.dir / "capath_crl_hash";
        std::filesystem::create_directories(caDir);
        const std::string certFile = (caDir / (std::string(hashName) + ".0")).string();
        const std::string crlFile = (caDir / (std::string(hashName) + ".r0")).string();
        {
            std::ofstream out(certFile, std::ios::binary);
            out << CaCertPem;
        }
        {
            std::ofstream out(crlFile, std::ios::binary);
            out << CaCrlPem;
        }
        LibreSslCtx* ctx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
        Require(ctx != nullptr);
        const std::string guestCaDir = tmp.aliasPrefix + "/capath_crl_hash";
        Require(SSL_CTX_load_verify_locations_nid_postfix(ctx, nullptr, guestCaDir.c_str()) == 1);
        auto* store = static_cast<LibreSslX509Store*>(SSL_CTX_get_cert_store_nid_postfix(ctx));
        Require(store != nullptr);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext sctx{};
        sctx.store = store;
        sctx.cert = leaf;
        Require(X509_verify_cert_nid_postfix(&sctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 23);
        FreeStoreCtxChain(sctx);
        SSL_CTX_free_nid_postfix(ctx);
    }

    {
        LibreSslX509* diffCert = ParsePemCert(DiffDerSelfSignedCertPem);
        Require(diffCert != nullptr);
        const std::string diffCrlPath = tmp.WriteText("diffder_self.crl", DiffDerSelfSignedCrlPem);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, diffCert) == 1);
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        Require(X509_load_crl_file_nid_postfix(lookup, diffCrlPath.c_str(), 1) == 1);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext sctx{};
        sctx.store = store;
        sctx.cert = diffCert;
        Require(X509_verify_cert_nid_postfix(&sctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 23);
        FreeStoreCtxChain(sctx);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(diffCert);
    }

    {
        LibreSslX509* badWild = ParsePemCert(BadWildcardCertPem);
        Require(badWild != nullptr);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, badWild) == 1);
        auto verifyBadWild = [&](const char* host, int expectedRet) {
            Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, host, 0) == 1);
            LibreSslX509StoreContext sctx{};
            sctx.store = store;
            sctx.cert = badWild;
            Require(X509_verify_cert_nid_postfix(&sctx) == expectedRet);
            if (expectedRet == 0) Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 62);
            FreeStoreCtxChain(sctx);
        };
        verifyBadWild("valid.example.test", 1);
        verifyBadWild("evil.com.", 0);
        verifyBadWild("evil..com", 0);
        verifyBadWild("1.2.3.4", 0);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(badWild);
    }

    {
        static constexpr char InteriorWildcardCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBcTCCARegAwIBAgICA+kwCgYIKoZIzj0EAwIwIDEeMBwGA1UEAwwVd2lsZGVk\n"
            "Z2UuZXhhbXBsZS50ZXN0MB4XDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFow\n"
            "IDEeMBwGA1UEAwwVd2lsZGVkZ2UuZXhhbXBsZS50ZXN0MFkwEwYHKoZIzj0CAQYI\n"
            "KoZIzj0DAQcDQgAEdlt4nU5vvV1GEOP6KeIWjBCWyyQcg9wUNIRpFucgHzkzHn5W\n"
            "v8zT+/ysYSGKHpP8QO76LhhrM4LfzHx7RUm9saNBMD8wDwYDVR0TAQH/BAUwAwEB\n"
            "/zAsBgNVHREEJTAjghBmKm8uZXhhbXBsZS50ZXN0gg9nKi5leGFtcGxlLnRlc3Qw\n"
            "CgYIKoZIzj0EAwIDSAAwRQIgE6B4lmATZ1zKBnewD0skxvjB2XKACESag6ESf7Sk\n"
            "GcMCIQCxxQ52WU1VVWO8fMrX2t1ISd3YeymCZx3rpa8YzKehJw==\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char FullWildcardCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBXTCCAQSgAwIBAgICA+owCgYIKoZIzj0EAwIwIDEeMBwGA1UEAwwVZnVsbHdp\n"
            "bGQuZXhhbXBsZS50ZXN0MB4XDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFow\n"
            "IDEeMBwGA1UEAwwVZnVsbHdpbGQuZXhhbXBsZS50ZXN0MFkwEwYHKoZIzj0CAQYI\n"
            "KoZIzj0DAQcDQgAECNbSoKmtt/bgOCfppgooXbd3MfeObyCus6IgNW+XyzvqekA/\n"
            "m35aJ8akxoZ0Yb5/h9AMp+D8HiUW7YuWIezubaMuMCwwDwYDVR0TAQH/BAUwAwEB\n"
            "/zAZBgNVHREEEjAQgg4qLmV4YW1wbGUudGVzdDAKBggqhkjOPQQDAgNHADBEAiAj\n"
            "nE9VM5+qWNYiVJ2cIKnmGUrDURwdKAgH1yo7kInsZAIgRi7YXGDS4vwyH2NKzXyi\n"
            "RQy6mRchMVDo08uIcTxiQvo=\n"
            "-----END CERTIFICATE-----\n";
        LibreSslX509* edgeCert = ParsePemCert(InteriorWildcardCertPem);
        LibreSslX509* fullWildCert = ParsePemCert(FullWildcardCertPem);
        Require(edgeCert != nullptr && fullWildCert != nullptr);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, edgeCert) == 1);
        Require(X509_STORE_add_cert_nid_postfix(store, fullWildCert) == 1);
        auto verifyHostFlags = [&](LibreSslX509* cert, const char* host, std::uint32_t flags, int expectedRet) {
            Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, host, 0) == 1);
            X509_VERIFY_PARAM_set_hostflags_nid_postfix(store->param, flags);
            LibreSslX509StoreContext sctx{};
            sctx.store = store;
            sctx.cert = cert;
            Require(X509_verify_cert_nid_postfix(&sctx) == expectedRet);
            if (expectedRet == 0) Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 62);
            FreeStoreCtxChain(sctx);
        };
        verifyHostFlags(edgeCert, "foo.example.test", 0, 0);
        verifyHostFlags(edgeCert, "goo.example.test", 0, 1);
        verifyHostFlags(edgeCert, "g.example.test", 0, 1);
        verifyHostFlags(edgeCert, "g.example.test", 0x4, 0);
        verifyHostFlags(fullWildCert, "xn--bcher-kva.example.test", 0, 1);
        verifyHostFlags(fullWildCert, "xn--bcher-kva.example.test", 0x4, 1);
        verifyHostFlags(fullWildCert, "sub.example.test", 0x4, 1);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(fullWildCert);
        X509_free_nid_postfix(edgeCert);
    }

    {
        static constexpr char BmpNameCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBHDCBw6ADAgECAgIH0TAKBggqhkjOPQQDAjANMQswCQYDVQQDHgIAQTAeFw0y\n"
            "MDAxMDEwMDAwMDBaFw00MDAxMDEwMDAwMDBaMA0xCzAJBgNVBAMeAgBBMFkwEwYH\n"
            "KoZIzj0CAQYIKoZIzj0DAQcDQgAEFwwyBRtNlsU4Sx5+rIh8CODd8Wq3nbbuGmsP\n"
            "3ep2wEmQhTG6ilqBgQdOPTfGnxEeCb9DPxFmMLu7FlDtO34IeqMTMBEwDwYDVR0T\n"
            "AQH/BAUwAwEB/zAKBggqhkjOPQQDAgNIADBFAiEA/6fpe+kM26l8QdU5CvCC4V9c\n"
            "L5bw0tFFMxkvrvtIRjgCIAqRFWZSUCNy0fK6QCBs51RyjenT9SDeugDLnDygg+tG\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char BmpNameCrlPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIGsMFMCAQEwCgYIKoZIzj0EAwIwDTELMAkGA1UEAx4CAEEXDTIwMDEwMTAwMDAw\n"
            "MFoXDTQwMDEwMTAwMDAwMFowFTATAgIH0RcNMjAwMTAyMDAwMDAwWjAKBggqhkjO\n"
            "PQQDAgNJADBGAiEA4KdsfoZR2a1vOgpLw+DDXZ7meMV1qxHUyS2YdzOf+iECIQCy\n"
            "IsWeLx/wpdx4yyAfPk3/DxARrX9fJfDdDm3mDquhoQ==\n"
            "-----END X509 CRL-----\n";
        static constexpr char MultiRdnCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBODCB36ADAgECAgILuTAKBggqhkjOPQQDAjAbMRkwCQYDVQQLDAJCQjAMBgNV\n"
            "BAMMBSAgQSAgMB4XDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFowGzEZMAkG\n"
            "A1UECwwCQkIwDAYDVQQDDAUgIEEgIDBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IA\n"
            "BHinq50ks2BHVMvwhIpajcLbRL3i0ai+umsrzj6KGevzCuRvTsQW8nyhguIivIHb\n"
            "gItxjYbvKYE3/daEHE8TJ9GjEzARMA8GA1UdEwEB/wQFMAMBAf8wCgYIKoZIzj0E\n"
            "AwIDSAAwRQIgeNzKwAIqA7yw5sDSCY5ysx4jQSo/T00m0FixYhE5b1YCIQDMljBi\n"
            "dA5RqC+MP9DeUTQCmfOPzVP4SpBllU7+YxfP2w==\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char MultiRdnCrlPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIG4MGECAQEwCgYIKoZIzj0EAwIwGzEZMAkGA1UECwwCQkIwDAYDVQQDDAUgIEEg\n"
            "IBcNMjAwMTAxMDAwMDAwWhcNNDAwMTAxMDAwMDAwWjAVMBMCAgu5Fw0yMDAxMDIw\n"
            "MDAwMDBaMAoGCCqGSM49BAMCA0cAMEQCIBiVwuyhh5+1qEq9FISybsuTLD8I9X8B\n"
            "rkNwXxvaVmuJAiB6H2TfKjAbjkyy84YdTaLN2db7L/IxPDBZ2VjGKsMrFQ==\n"
            "-----END X509 CRL-----\n";
        auto verifyCanonicalHashes = [&](const char* certPem, const char* crlPem, std::uint32_t expectedHash,
                                         const char* dirName, const char* hashStr) {
            LibreSslX509* c = ParsePemCert(certPem);
            Require(c != nullptr);
            std::uint32_t subjHash = 0;
            Require(LibreSslX509SubjectHash_nid_no_patch(c, &subjHash));
            Require(subjHash == expectedHash);
            LibreSsl::Bio* bio = BIO_new_mem_buf_nid_postfix(const_cast<char*>(crlPem), static_cast<int>(std::strlen(crlPem)));
            Require(bio != nullptr);
            LibreSslStack* infos = PEM_X509_INFO_read_bio_nid_postfix(bio, nullptr, nullptr, nullptr);
            Require(infos != nullptr && infos->num == 1);
            auto* info = reinterpret_cast<LibreSslX509Info*>(infos->data[0]);
            Require(info != nullptr && info->crl != nullptr);
            std::uint32_t crlHash = 0;
            Require(LibreSslX509CrlIssuerHash_nid_no_patch(static_cast<const LibreSslX509Crl*>(info->crl), &crlHash));
            Require(crlHash == expectedHash);
            sk_pop_free_nid_postfix(infos, reinterpret_cast<StackElementFree>(X509_INFO_free_nid_postfix));
            BIO_free_nid_postfix(bio);

            const std::filesystem::path caDir = tmp.dir / dirName;
            std::filesystem::create_directories(caDir);
            {
                std::ofstream out((caDir / (std::string(hashStr) + ".0")).string(), std::ios::binary);
                out << certPem;
            }
            {
                std::ofstream out((caDir / (std::string(hashStr) + ".r0")).string(), std::ios::binary);
                out << crlPem;
            }
            LibreSslCtx* ctx = SSL_CTX_new_nid_postfix(TLS_client_method_nid_postfix());
            Require(ctx != nullptr);
            const std::string guestDir = tmp.aliasPrefix + "/" + dirName;
            Require(SSL_CTX_load_verify_locations_nid_postfix(ctx, nullptr, guestDir.c_str()) == 1);
            auto* store = static_cast<LibreSslX509Store*>(SSL_CTX_get_cert_store_nid_postfix(ctx));
            Require(store != nullptr && X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
            LibreSslX509StoreContext sctx{};
            sctx.store = store;
            sctx.cert = c;
            Require(X509_verify_cert_nid_postfix(&sctx) == 0);
            Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 23);
            FreeStoreCtxChain(sctx);
            SSL_CTX_free_nid_postfix(ctx);
            X509_free_nid_postfix(c);
        };
        static constexpr char Ia5NameCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBTTCB86ADAgECAgIKATAKBggqhkjOPQQDAjAdMRswGQYKCZImiZPyLGQBGRYL\n"
            "ICBFeGFtcGxlICAwHhcNMjAwMTAxMDAwMDAwWhcNNDAwMTAxMDAwMDAwWjAdMRsw\n"
            "GQYKCZImiZPyLGQBGRYLICBFeGFtcGxlICAwWTATBgcqhkjOPQIBBggqhkjOPQMB\n"
            "BwNCAAQ3DBcCf49Y6rDFUjxyvZNZpUK12P3WF01pJkX2Eaw+TZrGnyLIFihitQMT\n"
            "zQFnPjGj3bd6Idv0Ha+oJ3aGam8AoyMwITAPBgNVHRMBAf8EBTADAQH/MA4GA1Ud\n"
            "DwEB/wQEAwIBBjAKBggqhkjOPQQDAgNJADBGAiEA3etdAR+KYGFP7dOVUb4vhLDL\n"
            "zyVqOXElyeSrZRSgkYACIQD4oDcNT/UqVgJTC+XGGz0VvW/XZuzWmVErLVjXkOUN\n"
            "bg==\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char Ia5NameCrlPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIG8MGMCAQEwCgYIKoZIzj0EAwIwHTEbMBkGCgmSJomT8ixkARkWCyAgRXhhbXBs\n"
            "ZSAgFw0yMDAxMDEwMDAwMDBaFw00MDAxMDEwMDAwMDBaMBUwEwICCgEXDTIwMDEw\n"
            "MjAwMDAwMFowCgYIKoZIzj0EAwIDSQAwRgIhAMLusoqswa5YfFRURwipbZ2z03cv\n"
            "foyURny096lnxfJkAiEA5IoHVGjtiK6Wy4QK9YnSzSSQ2CD5Q5jvWE0w1nKRmks=\n"
            "-----END X509 CRL-----\n";
        verifyCanonicalHashes(BmpNameCertPem, BmpNameCrlPem, 0x20b69a40u, "capath_bmp_ref", "20b69a40");
        verifyCanonicalHashes(MultiRdnCertPem, MultiRdnCrlPem, 0x0580db6du, "capath_rdn_ref", "0580db6d");
        verifyCanonicalHashes(Ia5NameCertPem, Ia5NameCrlPem, 0x5377a75cu, "capath_ia5_ref", "5377a75c");
    }

    {
        static constexpr char BmpCnHostCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBWDCB/6ADAgECAgIKAjAKBggqhkjOPQQDAjArMSkwJwYDVQQDHiAAYgBtAHAA\n"
            "LgBlAHgAYQBtAHAAbABlAC4AdABlAHMAdDAeFw0yMDAxMDEwMDAwMDBaFw00MDAx\n"
            "MDEwMDAwMDBaMCsxKTAnBgNVBAMeIABiAG0AcAAuAGUAeABhAG0AcABsAGUALgB0\n"
            "AGUAcwB0MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEsuY9O6EqTUIRGCw8PTit\n"
            "14gBIuOKCupH2Iez4P5++3C5cyC5X82jWkcfgSqM1VhMp2CGCCbV+ZXndZF9eAkF\n"
            "p6MTMBEwDwYDVR0TAQH/BAUwAwEB/zAKBggqhkjOPQQDAgNIADBFAiEA6m3PGYxQ\n"
            "KtNNtTwfNtj1NgIAG4EIx4aOnkk1u4Omxq0CICbuGb4d+Jx8vDJJhMEi6Kki9o3P\n"
            "iirh1Wo1xuXo4t0b\n"
            "-----END CERTIFICATE-----\n";
        LibreSslX509* bmpHostCert = ParsePemCert(BmpCnHostCertPem);
        Require(bmpHostCert != nullptr);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, bmpHostCert) == 1);
        auto verifyBmpHost = [&](const char* host, int expectedRet) {
            Require(X509_VERIFY_PARAM_set1_host_nid_postfix(store->param, host, 0) == 1);
            LibreSslX509StoreContext sctx{};
            sctx.store = store;
            sctx.cert = bmpHostCert;
            Require(X509_verify_cert_nid_postfix(&sctx) == expectedRet);
            if (expectedRet == 0) Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 62);
            FreeStoreCtxChain(sctx);
        };
        verifyBmpHost("bmp.example.test", 1);
        verifyBmpHost("other.example.test", 0);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(bmpHostCert);
    }

    {
        static constexpr char NoCrlSignLeafCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBOjCB4qADAgECAgIPoTAKBggqhkjOPQQDAjAdMRswGQYDVQQDExJOT0NSTC5F\n"
            "WEFNUExFLlRFU1QwHhcNMjAwMTAxMDAwMDAwWhcNNDAwMTAxMDAwMDAwWjAdMRsw\n"
            "GQYDVQQDDBJub2NybC5leGFtcGxlLnRlc3QwWTATBgcqhkjOPQIBBggqhkjOPQMB\n"
            "BwNCAAT6/MgH1Wcl4HV/KtNGQYEzFjIFfiUqo249B2IW7dJ33ihjTsuQrc5kN+pm\n"
            "0fruKpHoF1IF1HmfhHXWwHNB/Y1MoxIwEDAOBgNVHQ8BAf8EBAMCB4AwCgYIKoZI\n"
            "zj0EAwIDRwAwRAIgYnrLDHgPDAvVcK/8/m+VXeudgMHPMszvR2NeA2wDI6cCIDdY\n"
            "33GAG/H7HCZ7yCS+5wvpk1ynj8wCYuKHnWxMiLhY\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char NoCrlSignLeafCrlPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIGkMEwCAQEwCgYIKoZIzj0EAwIwHTEbMBkGA1UEAwwSbm9jcmwuZXhhbXBsZS50\n"
            "ZXN0Fw0yMDAxMDEwMDAwMDBaFw00MDAxMDEwMDAwMDBaMAoGCCqGSM49BAMCA0gA\n"
            "MEUCIQDXhsFGxaC7Ul/bIHbruOnmlTQmKefsVjAHC25Ckaec9wIgRxCVBMYTapJb\n"
            "KzAVWEDZ6ri4l0MKrcjh+isughAxpqk=\n"
            "-----END X509 CRL-----\n";
        LibreSslX509* noCrlSignCert = ParsePemCert(NoCrlSignLeafCertPem);
        Require(noCrlSignCert != nullptr);
        const std::string crlPath = tmp.WriteText("nocrl_sign.crl", NoCrlSignLeafCrlPem);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, noCrlSignCert) == 1);
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        Require(X509_load_crl_file_nid_postfix(lookup, crlPath.c_str(), 1) == 1);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext sctx{};
        sctx.store = store;
        sctx.cert = noCrlSignCert;
        Require(X509_verify_cert_nid_postfix(&sctx) == 0);
        Require(X509_STORE_CTX_get_error_nid_postfix(&sctx) == 8);
        FreeStoreCtxChain(sctx);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(noCrlSignCert);
    }

    {
        static constexpr char DualCrlLeafCertPem[] =
            "-----BEGIN CERTIFICATE-----\n"
            "MIIBQDCB56ADAgECAgITiTAKBggqhkjOPQQDAjAfMR0wGwYDVQQDDBRkdWFsY3Js\n"
            "LmV4YW1wbGUudGVzdDAeFw0yMDAxMDEwMDAwMDBaFw00MDAxMDEwMDAwMDBaMB8x\n"
            "HTAbBgNVBAMMFGR1YWxjcmwuZXhhbXBsZS50ZXN0MFkwEwYHKoZIzj0CAQYIKoZI\n"
            "zj0DAQcDQgAEiBgyX2O5AXGQmOeKXrpdpW8a4jeILJYPn68SLXvpz9L1xP5MA802\n"
            "8dbgY10KTWQWES/1SmiSxOZZ6sBh9hEMrqMTMBEwDwYDVR0TAQH/BAUwAwEB/zAK\n"
            "BggqhkjOPQQDAgNIADBFAiEA6uLlewdJ+Kp8MwmCAxbXJX6OGfWKS3+MW0vdy1gS\n"
            "1+ACIAp9HWXIwiRDNX6B2/eSqr/cE+l+GrdVjV2zURH8EkJH\n"
            "-----END CERTIFICATE-----\n";
        static constexpr char DualCrlExpiredPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIGnME4CAQEwCgYIKoZIzj0EAwIwHzEdMBsGA1UEAxMURFVBTENSTC5FWEFNUExF\n"
            "LlRFU1QXDTIwMDEwMTAwMDAwMFoXDTIxMDEwMTAwMDAwMFowCgYIKoZIzj0EAwID\n"
            "SQAwRgIhAPruaGxUdnlx/JVwdg+MVJyG4ZTvKzjFYo9MGY+7W74EAiEAkX/HHviO\n"
            "gEw2sj6zTIh0qhfw7XNLonZ4tm9Rv5tf8Yk=\n"
            "-----END X509 CRL-----\n";
        static constexpr char DualCrlCurrentPem[] =
            "-----BEGIN X509 CRL-----\n"
            "MIGnME4CAQEwCgYIKoZIzj0EAwIwHzEdMBsGA1UEAwwUZHVhbGNybC5leGFtcGxl\n"
            "LnRlc3QXDTIwMDEwMTAwMDAwMFoXDTQwMDEwMTAwMDAwMFowCgYIKoZIzj0EAwID\n"
            "SQAwRgIhAPzfZCyixy/293dEcHyUsg+rof+4A2oEK/Zk4nVZCAKBAiEAxHQZCZDF\n"
            "cnpi1bYIW2dzIHwZ8jpwjFlMlcE8jrhEG1Q=\n"
            "-----END X509 CRL-----\n";
        LibreSslX509* dualCert = ParsePemCert(DualCrlLeafCertPem);
        Require(dualCert != nullptr);
        const std::string expPath = tmp.WriteText("dual_expired.crl", DualCrlExpiredPem);
        const std::string curPath = tmp.WriteText("dual_current.crl", DualCrlCurrentPem);
        LibreSslX509Store* store = X509_STORE_new_nid_postfix();
        Require(X509_STORE_add_cert_nid_postfix(store, dualCert) == 1);
        LibreSslX509Lookup* lookup = X509_STORE_add_lookup_nid_postfix(store, X509_LOOKUP_file_nid_postfix());
        Require(X509_load_crl_file_nid_postfix(lookup, expPath.c_str(), 1) == 1);
        Require(X509_load_crl_file_nid_postfix(lookup, curPath.c_str(), 1) == 1);
        Require(X509_STORE_set_flags_nid_postfix(store, 0x4) == 1);
        LibreSslX509StoreContext sctx{};
        sctx.store = store;
        sctx.cert = dualCert;
        Require(X509_verify_cert_nid_postfix(&sctx) == 1);
        FreeStoreCtxChain(sctx);
        X509_STORE_free_nid_postfix(store);
        X509_free_nid_postfix(dualCert);
    }

    X509_free_nid_postfix(cnCert);
    X509_free_nid_postfix(pwCert);
    X509_free_nid_postfix(interLeaf);
    X509_free_nid_postfix(inter);
    X509_free_nid_postfix(leaf);
    X509_free_nid_postfix(ca);
}

}

int main() {
    const std::array<void*, 10> api {};
    ApplicationHeapRegister_nid_no_patch(api.data());
    TempDir tmp;
    TestEcPrivateKeyAndEvp();
    TestD2iX509PubkeyAndPem();
    TestX509ExtensionsAndIssued();
    TestX509StoreCrlAndVerifyCert(tmp);
    TestSslCtxAndSslCertAndKey(tmp);
    TestSslSessionAndPeerCerts();
    TestReviewRegressions(tmp);
    return 0;
}
