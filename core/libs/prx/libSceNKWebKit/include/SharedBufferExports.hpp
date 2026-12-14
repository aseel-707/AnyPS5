#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/src/KeyedDecoderAbi.hpp"
#include "prx/libSceNKWebKit/src/SharedBufferAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfMemoryTypes.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"

#include <cstddef>
#include <cstdint>

extern "C" {

WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEv(WebCore::SharedBuffer** result);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEPKcm(WebCore::SharedBuffer** result, const char* data, std::size_t size);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEPKhm(WebCore::SharedBuffer** result, const unsigned char* data, std::size_t size);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(WebCore::SharedBuffer** result, WebCore::SharedBufferCharVector* data);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer6createEON3WTF6VectorIhLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(WebCore::SharedBuffer** result, WebCore::SharedBufferByteVector* data);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer21createFromReadingFileERKN3WTF6StringE(WebCore::SharedBuffer** result, const NKWebKit::WtfAbi::String* filePath);
WebCore::SharedBuffer** APS5_VABI _ZN7WebCore12SharedBuffer24createWithContentsOfFileERKN3WTF6StringE(WebCore::SharedBuffer** result, const NKWebKit::WtfAbi::String* filePath);

void APS5_VABI _ZN7WebCore12SharedBufferC1Ev(WebCore::SharedBuffer* self);
void APS5_VABI _ZN7WebCore12SharedBufferC2Ev(WebCore::SharedBuffer* self);
void APS5_VABI _ZN7WebCore12SharedBufferC1EPKcm(WebCore::SharedBuffer* self, const char* data, std::size_t size);
void APS5_VABI _ZN7WebCore12SharedBufferC2EPKcm(WebCore::SharedBuffer* self, const char* data, std::size_t size);
void APS5_VABI _ZN7WebCore12SharedBufferC1EPKhm(WebCore::SharedBuffer* self, const unsigned char* data, std::size_t size);
void APS5_VABI _ZN7WebCore12SharedBufferC2EPKhm(WebCore::SharedBuffer* self, const unsigned char* data, std::size_t size);
void APS5_VABI _ZN7WebCore12SharedBufferC1EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(WebCore::SharedBuffer* self, WebCore::SharedBufferCharVector* data);
void APS5_VABI _ZN7WebCore12SharedBufferC2EON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(WebCore::SharedBuffer* self, WebCore::SharedBufferCharVector* data);
void APS5_VABI _ZN7WebCore12SharedBufferC1EON3WTF14FileSystemImpl14MappedFileDataE(WebCore::SharedBuffer* self, WTF::MappedFileData* mappedFileData);
void APS5_VABI _ZN7WebCore12SharedBufferC2EON3WTF14FileSystemImpl14MappedFileDataE(WebCore::SharedBuffer* self, WTF::MappedFileData* mappedFileData);
void APS5_VABI _ZN7WebCore12SharedBufferD1Ev(WebCore::SharedBuffer* self);
void APS5_VABI _ZN7WebCore12SharedBufferD2Ev(WebCore::SharedBuffer* self);

void APS5_VABI _ZN7WebCore12SharedBuffer5clearEv(WebCore::SharedBuffer* self);
void APS5_VABI _ZN7WebCore12SharedBuffer6appendERKS0_(WebCore::SharedBuffer* self, const WebCore::SharedBuffer* data);
void APS5_VABI _ZN7WebCore12SharedBuffer6appendEPKcm(WebCore::SharedBuffer* self, const char* data, std::size_t length);
void APS5_VABI _ZN7WebCore12SharedBuffer6appendEON3WTF6VectorIcLm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(WebCore::SharedBuffer* self, WebCore::SharedBufferCharVector* data);

const char* APS5_VABI _ZNK7WebCore12SharedBuffer4dataEv(const WebCore::SharedBuffer* self);
const std::uint8_t* APS5_VABI _ZNK7WebCore12SharedBuffer14dataAsUInt8PtrEv(const WebCore::SharedBuffer* self);
std::size_t APS5_VABI _ZNK7WebCore12SharedBuffer4sizeEv(const WebCore::SharedBuffer* self);
bool APS5_VABI _ZNK7WebCore12SharedBuffer7isEmptyEv(const WebCore::SharedBuffer* self);
void APS5_VABI _ZNK7WebCore12SharedBuffer21combineIntoOneSegmentEv(const WebCore::SharedBuffer* self);
WebCore::SharedBuffer** APS5_VABI _ZNK7WebCore12SharedBuffer4copyEv(WebCore::SharedBuffer** result, const WebCore::SharedBuffer* self);
WebCore::SharedBufferDataView* APS5_VABI _ZNK7WebCore12SharedBuffer11getSomeDataEm(WebCore::SharedBufferDataView* result, const WebCore::SharedBuffer* self, std::size_t position);
const WebCore::SharedBufferDataSegmentVectorEntry* APS5_VABI _ZNK7WebCore12SharedBuffer5beginEv(const WebCore::SharedBuffer* self);
const WebCore::SharedBufferDataSegmentVectorEntry* APS5_VABI _ZNK7WebCore12SharedBuffer3endEv(const WebCore::SharedBuffer* self);
bool APS5_VABI _ZNK7WebCore12SharedBuffereqERKS0_(const WebCore::SharedBuffer* self, const WebCore::SharedBuffer* other);
bool APS5_VABI _ZNK7WebCore12SharedBufferneERKS0_(const WebCore::SharedBuffer* self, const WebCore::SharedBuffer* other);
NKWebKit::WtfAbi::String APS5_VABI _ZNK7WebCore12SharedBuffer11toHexStringEv(const WebCore::SharedBuffer* self);
NKWebKit::WebCoreAbi::KeyedDecoderPtr APS5_VABI _ZNK7WebCore12SharedBuffer7decoderEv(const WebCore::SharedBuffer* self);
void APS5_VABI _ZNK7WebCore12SharedBuffer23hintMemoryNotNeededSoonEv(const WebCore::SharedBuffer* self);

const char* APS5_VABI _ZNK7WebCore12SharedBuffer11DataSegment4dataEv(const WebCore::SharedBufferDataSegment* self);
std::size_t APS5_VABI _ZNK7WebCore12SharedBuffer11DataSegment4sizeEv(const WebCore::SharedBufferDataSegment* self);

void APS5_VABI _ZN7WebCore20SharedBufferDataViewC1EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(WebCore::SharedBufferDataView* self, WebCore::SharedBufferDataSegment** segment, std::size_t positionWithinSegment);
void APS5_VABI _ZN7WebCore20SharedBufferDataViewC2EON3WTF3RefINS_12SharedBuffer11DataSegmentENS1_13DumbPtrTraitsIS4_EEEEm(WebCore::SharedBufferDataView* self, WebCore::SharedBufferDataSegment** segment, std::size_t positionWithinSegment);
void APS5_VABI _ZN7WebCore20SharedBufferDataViewC1ERKS0_(WebCore::SharedBufferDataView* self, const WebCore::SharedBufferDataView* other);
void APS5_VABI _ZN7WebCore20SharedBufferDataViewC2ERKS0_(WebCore::SharedBufferDataView* self, const WebCore::SharedBufferDataView* other);
void APS5_VABI _ZN7WebCore20SharedBufferDataViewD1Ev(WebCore::SharedBufferDataView* self);
void APS5_VABI _ZN7WebCore20SharedBufferDataViewD2Ev(WebCore::SharedBufferDataView* self);
WebCore::SharedBufferDataView* APS5_VABI _ZN7WebCore20SharedBufferDataViewaSERKS0_(WebCore::SharedBufferDataView* self, const WebCore::SharedBufferDataView* other);
const char* APS5_VABI _ZNK7WebCore20SharedBufferDataView4dataEv(const WebCore::SharedBufferDataView* self);
std::size_t APS5_VABI _ZNK7WebCore20SharedBufferDataView4sizeEv(const WebCore::SharedBufferDataView* self);

}
