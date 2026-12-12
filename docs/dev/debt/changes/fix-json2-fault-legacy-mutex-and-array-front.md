# libSceJson2

## change [Legacy auxiliary-cleanup termination]

- [Legacy auxiliary-cleanup termination](../../../core/libs/prx/libSceJson2/Export.cpp) - a missing recovery mutex after auxiliary-release callbacks raises `GuestFault_nid_no_patch` at legacy map cleanup, before kernel use. Eight reference probes across both Value destructor aliases returned termination success, then faulted through a null mutex slot at the substituted kernel boundary; these are not console measurements. Ninety-two termination-only production cases cover 84 returning reference cases and eight `GuestFault_nid_no_patch` cases. Checks preserve eleven module resources plus the observed null free, release prefixes, auxiliary state, allocator identities and retry. Termination itself remains allowed so its callback can reinitialize before cleanup resumes. Thrown callbacks remain unverified.

## change [sce::Json::Array storage and iterators]

- [sce::Json::Array storage and iterators](../../../core/libs/prx/libSceJson2/Export.cpp) - nested value-copy allocator failures, shared concurrent allocation-operation accounting and legacy parent binding remain incomplete. Header, sentinel, node and iterator allocation follow `0xb2d0`, `0xb410`, `0xb540`, `0xb6f0` and `0xb130`; local contract tests cover scalar/nested copies and partial ownership. Failed node allocation in `push_back` removes the existing last entry, following `0xb880`; this behavior is verified against the inspected module only. Circular traversal follows `0xb250` and `0xb290`; large advances reduce complete cycles without changing the resulting node. `front` on a partial header with no sentinel raises `GuestFault_nid_no_patch` instead of dereferencing null. Full Linux/Windows execution is unverified.
