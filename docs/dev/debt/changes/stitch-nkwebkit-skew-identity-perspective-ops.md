# libSceNKWebKit

## remove `_ZN7WebCore26IdentityTransformOperation6createEv`

## add Functional

- [SkewTransformOperation and IdentityTransformOperation](../../../core/libs/prx/libSceNKWebKit/src/SkewIdentityTransformOperation.cpp) (libSceNKWebKit) - not compared with a console module. Follows WebKit `c55364d53f97` 10-slot `TransformOperation` vtable, 16-byte `LegacyTransformOperation` base (`OperationType` at offset 12: `SKEW_X` 9, `SKEW_Y` 10, `SKEW` 11, `IDENTITY` 20), and non-trivial `TransformOperationOwnedRef` sret ABI for `create`, `clone` and `blend`. Null, unreadable, unwritable guest pointers or non-skew `OperationType` fault via `GuestFault_nid_no_patch`. Closes when: compared with a console module.
- [PerspectiveTransformOperation blend and dump](../../../core/libs/prx/libSceNKWebKit/src/PerspectiveTransformOperation.cpp) (libSceNKWebKit) - not compared with a console module. `blend` interpolates reciprocal perspective (`-1/p`) and clamps to a non-negative integer `Fixed` `LegacyLength`; `dump` formats `perspective(<length>)` into `WTF::TextStream`. Null, unreadable or unwritable guest pointers fault via `GuestFault_nid_no_patch`; calculated lengths throw. Closes when: compared with a console module.
