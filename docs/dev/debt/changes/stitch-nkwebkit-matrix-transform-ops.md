# libSceNKWebKit

## remove `_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE`

## remove `_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE`

## add Functional

- [MatrixTransformOperation and Matrix3DTransformOperation](../../../core/libs/prx/libSceNKWebKit/src/MatrixTransformOperation.cpp) (libSceNKWebKit) - console ABI, 10-slot vtable layout (null RTTI typeinfo), and floating-point blend parity are unverified against a console module. All 31 exports follow pinned WebKit `c55364d53f971f63a709976f168d932d558b8909` (`MatrixTransformOperation`, `Matrix3DTransformOperation`, and `TransformationMatrix::blend` 2D/4x4 decomposition) with `WTF::fastMalloc`/`fastFree` and explicit `result`-slot `Ref` sret returns. Null, unreadable, or unwritable guest `result`, `self`, `other`, `from`, `TransformationMatrix`, `FloatSize`, and `TextStream` (including backing `StringImpl` storage) pointers, invalid/non-live `self` receivers or `m_refCount` zero/overflow on `clone`/retained `blend`, and non-WTF-allocated or wrong-class receivers passed to deleting destructors (`D0Ev`) fault via `GuestFault_nid_no_patch`. Closes when: compared with a console module.
