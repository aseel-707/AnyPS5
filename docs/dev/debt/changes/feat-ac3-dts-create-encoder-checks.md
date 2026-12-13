# libSceAc3Enc

## change [sceAc3EncCreateEncoder]

- [sceAc3EncCreateEncoder](../../../core/libs/prx/libSceAc3Enc/Export.cpp) (libSceAc3Enc) - the AJMI context is initialized on the first valid create request. How firmware 13.42 initializes the context and what it does with initialization failures remain unread. The setup record, AJMI result mapping and instance handle follow [BunnyFl's disassembly](https://github.com/boykopovar/AnyPS5/issues/21863#issuecomment-6940149738). AnyPS5's AJM instance exhaustion also maps to 0x80E0000A. Failed guest output copies return 0x80E00002 and release the instance. Console output pointer faults and setup results are unmeasured.

## change [The answers without an encoder]

- [AC-3 encode and delete](../../../core/libs/prx/libSceAc3Enc/Export.cpp) (libSceAc3Enc) - DeleteEncoder destroys the current AJMI instance, retries the privileged transient error and clears the handle. AnyPS5 returns the final destroy result. Firmware 13.42 was read through the handle reset. Encode, EncodeAsync and Flush reject an invalid handle and throw for a live handle. Only their handle argument is known. WaitEncode returns 0x80E00009 and IsEncoding returns 0 because no asynchronous encode is supported.

# libSceDtsEnc

## change [sceDtsEncCreateEncoder]

- [sceDtsEncCreateEncoder](../../../core/libs/prx/libSceDtsEnc/Export.cpp) (libSceDtsEnc) - validates firmware 13.42's single-instance and argument checks ([reading](https://github.com/boykopovar/AnyPS5/issues/21863#issuecomment-6940149738), disassembly only, not run on a console): `0x80FA0008` while an encoder exists, `0x80FA0002` for a null `handle` or `p`, `0x80FA0003` unless `p+0x04` (channels) is 6, `0x80FA0004` unless `p+0x08` (rate) is 48000, `0x80FA0006` unless `p+0x0c` (mode) is 0 or 1, and `0x80FA0007` unless `p+0x10` is 0. Allocates a local encoder handle without an AJM backend because the DTS AJM codec ID and setup record remain unread; failed guest handle copies return `0x80FA0002` without activating state.

## change [The answers without an encoder]

- [DTS encode and delete](../../../core/libs/prx/libSceDtsEnc/Export.cpp) (libSceDtsEnc) - DeleteEncoder validates the active handle and clears encoder state. Encode, EncodeAsync and Flush reject an invalid handle with `0x80FA0001` and throw for a live handle; only their handle argument is known. WaitEncode returns `0x80FA0009` and IsEncoding returns 0 because no asynchronous encode is supported.

## add Silent stubs

- [sceDtsEncCreateEncoder](../../../core/libs/prx/libSceDtsEnc/Export.cpp) (libSceDtsEnc) - returns 0 with a local-only handle after validating arguments without creating a DTS encoder backend because the DTS AJM codec ID and setup record remain unread.
- [sceDtsEncIsEncoding](../../../core/libs/prx/libSceDtsEnc/Export.cpp) (libSceDtsEnc) - returns 0 (not encoding) because asynchronous DTS encoding is not implemented.
- [sceDtsEncWaitEncode](../../../core/libs/prx/libSceDtsEnc/Export.cpp) (libSceDtsEnc) - returns `0x80FA0009` (`SCE_DTSENC_ERROR_NOT_ENCODING`) because asynchronous DTS encoding is not implemented.
