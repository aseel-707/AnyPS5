#pragma once

#include "SceTypes.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libSceNKWebKit/src/RangeAbi.hpp"

#include <cstdint>

extern "C" {

NKWebKit::WebCoreAbi::Range** APS5_VABI _ZN7WebCore5Range6createERNS_8DocumentE(
    NKWebKit::WebCoreAbi::Range** result, NKWebKit::WebCoreAbi::Node* document);
void APS5_VABI _ZN7WebCore5RangeD1Ev(NKWebKit::WebCoreAbi::Range* self);
void APS5_VABI _ZN7WebCore5RangeD2Ev(NKWebKit::WebCoreAbi::Range* self);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range8setStartEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node** refNode, std::uint32_t offset);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range6setEndEON3WTF3RefINS_4NodeENS1_13DumbPtrTraitsIS3_EEEEj(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node** refNode, std::uint32_t offset);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range14setStartBeforeERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range13setStartAfterERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range12setEndBeforeERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range11setEndAfterERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
void APS5_VABI _ZN7WebCore5Range8collapseEb(NKWebKit::WebCoreAbi::Range* self, bool toStart);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range10selectNodeERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
NKWebKit::WebCoreAbi::RangeExceptionOrVoid* APS5_VABI _ZN7WebCore5Range18selectNodeContentsERNS_4NodeE(
    NKWebKit::WebCoreAbi::RangeExceptionOrVoid* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
void APS5_VABI _ZN7WebCore5Range6detachEv(NKWebKit::WebCoreAbi::Range* self);
NKWebKit::WebCoreAbi::Range** APS5_VABI _ZNK7WebCore5Range10cloneRangeEv(
    NKWebKit::WebCoreAbi::Range** result, const NKWebKit::WebCoreAbi::Range* self);
bool APS5_VABI _ZNK7WebCore5Range19boundaryPointsValidEv(const NKWebKit::WebCoreAbi::Range* self);
NKWebKit::WebCoreAbi::Node* APS5_VABI _ZNK7WebCore5Range9firstNodeEv(const NKWebKit::WebCoreAbi::Range* self);
NKWebKit::WebCoreAbi::ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range21compareBoundaryPointsENS0_10CompareHowERKS0_(
    NKWebKit::WebCoreAbi::ExceptionOrInt16* result, const NKWebKit::WebCoreAbi::Range* self,
    std::uint32_t how, const NKWebKit::WebCoreAbi::Range* sourceRange);
NKWebKit::WebCoreAbi::ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range32compareBoundaryPointsForBindingsEtRKS0_(
    NKWebKit::WebCoreAbi::ExceptionOrInt16* result, const NKWebKit::WebCoreAbi::Range* self,
    std::uint16_t how, const NKWebKit::WebCoreAbi::Range* sourceRange);
NKWebKit::WebCoreAbi::ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range12comparePointERNS_4NodeEj(
    NKWebKit::WebCoreAbi::ExceptionOrInt16* result, const NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode, std::uint32_t offset);
NKWebKit::WebCoreAbi::ExceptionOrBool* APS5_VABI _ZN7WebCore5Range14isPointInRangeERNS_4NodeEj(
    NKWebKit::WebCoreAbi::ExceptionOrBool* result, NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode, std::uint32_t offset);
NKWebKit::WebCoreAbi::ExceptionOrInt16* APS5_VABI _ZNK7WebCore5Range11compareNodeERNS_4NodeE(
    NKWebKit::WebCoreAbi::ExceptionOrInt16* result, const NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
NKWebKit::WebCoreAbi::ExceptionOrBool* APS5_VABI _ZNK7WebCore5Range14intersectsNodeERNS_4NodeE(
    NKWebKit::WebCoreAbi::ExceptionOrBool* result, const NKWebKit::WebCoreAbi::Range* self,
    NKWebKit::WebCoreAbi::Node* refNode);
bool APS5_VABI _ZNK7WebCore5Range8containsERKS0_(
    const NKWebKit::WebCoreAbi::Range* self, const NKWebKit::WebCoreAbi::Range* other);
NKWebKit::WtfAbi::StringImpl** APS5_VABI _ZNK7WebCore5Range8toStringEv(
    NKWebKit::WtfAbi::StringImpl** result, const NKWebKit::WebCoreAbi::Range* self);

}
