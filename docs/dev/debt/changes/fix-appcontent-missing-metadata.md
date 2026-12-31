# libSceAppContent

## add Functional

- [sceAppContentAppParamGetInt](../../../core/libs/prx/libSceAppContent/Export.cpp) (libSceAppContent) - no console response is known for an incomplete installation missing both `app0/sce_sys/param.json` and `param.sfo`. For the four user-defined integer IDs, AnyPS5 returns its existing `SCE_APP_CONTENT_ERROR_NOT_FOUND` without writing a value and allows a later retry. This is a host fallback for the [reported startup failure](https://github.com/boykopovar/AnyPS5/issues/31074). A malformed manifest still raises its parser diagnostic. Other metadata callers keep the missing-file exception.
