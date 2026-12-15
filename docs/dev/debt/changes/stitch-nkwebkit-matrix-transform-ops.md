# libSceNKWebKit

## remove `_ZN7WebCore24MatrixTransformOperation6createERKNS_20TransformationMatrixE`

## remove `_ZN7WebCore26Matrix3DTransformOperation6createERKNS_20TransformationMatrixE`

## add Functional

- [MatrixTransformOperation and Matrix3DTransformOperation](../../../core/libs/prx/libSceNKWebKit/src/MatrixTransformOperation.cpp) (libSceNKWebKit) - console ABI, 10-slot vtable layout (null RTTI typeinfo), and floating-point blend parity are unverified against a console module. All 31 exports follow pinned WebKit `c55364d53f971f63a709976f168d932d558b8909` (`MatrixTransformOperation`, `Matrix3DTransformOperation`, and 2D/4x4 `TransformationMatrix::blend`) with `WTF::fastMalloc`/`fastFree` and explicit `result`-slot `Ref` sret returns. Null/unreadable/unwritable guest pointers (`result`, `self`, `other`, `from`, `TransformationMatrix`, `FloatSize`, `TextStream` and backing `StringImpl`), invalid/non-live/wrong-vtable/wrong-type/`m_refCount` zero-or-overflow receivers or same-type operands across all operation-taking exports, and non-WTF-allocated, placement, retained, or non-live `D0Ev` receivers fault via `GuestFault_nid_no_patch`. Closes when: compared with a console module.
