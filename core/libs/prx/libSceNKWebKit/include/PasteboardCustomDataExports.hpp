#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/include/WtfValueExports.hpp"
#include "prx/libSceNKWebKit/src/PasteboardCustomDataAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfStringAbi.hpp"
#include "prx/libSceNKWebKit/src/WtfVector.hpp"

extern "C" {

NKWebKit::WebCoreAbi::PasteboardCustomData* APS5_VABI _ZN7WebCore20PasteboardCustomData22fromPersistenceDecoderEON3WTF11Persistence7DecoderE(
    NKWebKit::WebCoreAbi::PasteboardCustomData* result,
    NKWebKit::WtfAbi::Decoder* decoder);

void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1EOS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1ERKS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC1Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self);
void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2EOS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2ERKS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryC2Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self);
NKWebKit::WebCoreAbi::PasteboardCustomDataEntry& APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryaSEOS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);
NKWebKit::WebCoreAbi::PasteboardCustomDataEntry& APS5_VABI _ZN7WebCore20PasteboardCustomData5EntryaSERKS1_(
    NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomDataEntry* other);

void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    NKWebKit::WtfAbi::String* origin,
    NKWebKit::WtfAbi::Vector<NKWebKit::WebCoreAbi::PasteboardCustomDataEntry>* data);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1EOS0_(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    NKWebKit::WebCoreAbi::PasteboardCustomData* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1ERKS0_(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomData* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC1Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2EON3WTF6StringEONS1_6VectorINS0_5EntryELm0ENS1_15CrashOnOverflowELm16ENS1_10FastMallocEEE(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    NKWebKit::WtfAbi::String* origin,
    NKWebKit::WtfAbi::Vector<NKWebKit::WebCoreAbi::PasteboardCustomDataEntry>* data);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2EOS0_(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    NKWebKit::WebCoreAbi::PasteboardCustomData* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2ERKS0_(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomData* other);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataC2Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataD1Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self);
void APS5_VABI _ZN7WebCore20PasteboardCustomDataD2Ev(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self);
NKWebKit::WebCoreAbi::PasteboardCustomData& APS5_VABI _ZN7WebCore20PasteboardCustomDataaSERKS0_(
    NKWebKit::WebCoreAbi::PasteboardCustomData* self,
    const NKWebKit::WebCoreAbi::PasteboardCustomData* other);

}
