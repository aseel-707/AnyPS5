#pragma once

#include "SceTypes.hpp"
#include "prx/libSceNKWebKit/src/WebCoreHitTestResultAbi.hpp"

extern "C" {

void APS5_VABI _ZN7WebCore13HitTestResultC1Ev(NKWebKit::WebCoreAbi::HitTestResult* self);
void APS5_VABI _ZN7WebCore13HitTestResultC2Ev(NKWebKit::WebCoreAbi::HitTestResult* self);
void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointE(NKWebKit::WebCoreAbi::HitTestResult* self, const WebCore::LayoutPoint* point);
void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointE(NKWebKit::WebCoreAbi::HitTestResult* self, const WebCore::LayoutPoint* point);
void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_11LayoutPointEjjjj(
    NKWebKit::WebCoreAbi::HitTestResult* self,
    const WebCore::LayoutPoint* centerPoint,
    unsigned topPadding,
    unsigned rightPadding,
    unsigned bottomPadding,
    unsigned leftPadding);
void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_11LayoutPointEjjjj(
    NKWebKit::WebCoreAbi::HitTestResult* self,
    const WebCore::LayoutPoint* centerPoint,
    unsigned topPadding,
    unsigned rightPadding,
    unsigned bottomPadding,
    unsigned leftPadding);
void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_15HitTestLocationE(
    NKWebKit::WebCoreAbi::HitTestResult* self,
    const NKWebKit::WebCoreAbi::LegacyHitTestLocation* location);
void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_15HitTestLocationE(
    NKWebKit::WebCoreAbi::HitTestResult* self,
    const NKWebKit::WebCoreAbi::LegacyHitTestLocation* location);
void APS5_VABI _ZN7WebCore13HitTestResultC1ERKNS_10LayoutRectE(NKWebKit::WebCoreAbi::HitTestResult* self, const WebCore::LayoutRect* rect);
void APS5_VABI _ZN7WebCore13HitTestResultC2ERKNS_10LayoutRectE(NKWebKit::WebCoreAbi::HitTestResult* self, const WebCore::LayoutRect* rect);
void APS5_VABI _ZN7WebCore13HitTestResultC1ERKS0_(NKWebKit::WebCoreAbi::HitTestResult* self, const NKWebKit::WebCoreAbi::HitTestResult* other);
void APS5_VABI _ZN7WebCore13HitTestResultC2ERKS0_(NKWebKit::WebCoreAbi::HitTestResult* self, const NKWebKit::WebCoreAbi::HitTestResult* other);
void APS5_VABI _ZN7WebCore13HitTestResultD1Ev(NKWebKit::WebCoreAbi::HitTestResult* self);
void APS5_VABI _ZN7WebCore13HitTestResultD2Ev(NKWebKit::WebCoreAbi::HitTestResult* self);
NKWebKit::WebCoreAbi::HitTestResult* APS5_VABI _ZN7WebCore13HitTestResultaSERKS0_(
    NKWebKit::WebCoreAbi::HitTestResult* self,
    const NKWebKit::WebCoreAbi::HitTestResult* other);

void APS5_VABI _ZN7WebCore13HitTestResult12setInnerNodeEPNS_4NodeE(NKWebKit::WebCoreAbi::HitTestResult* self, NKWebKit::WebCoreAbi::Node* node);
const NKWebKit::WebCoreAbi::HitTestNodeSet* APS5_VABI _ZNK7WebCore13HitTestResult19listBasedTestResultEv(const NKWebKit::WebCoreAbi::HitTestResult* self);
NKWebKit::WebCoreAbi::Node* APS5_VABI _ZNK7WebCore13HitTestResult21innerNonSharedElementEv(const NKWebKit::WebCoreAbi::HitTestResult* self);
NKWebKit::WebCoreAbi::Node* APS5_VABI _ZNK7WebCore13HitTestResult13targetElementEv(const NKWebKit::WebCoreAbi::HitTestResult* self);
NKWebKit::WebCoreAbi::Frame* APS5_VABI _ZNK7WebCore13HitTestResult14innerNodeFrameEv(const NKWebKit::WebCoreAbi::HitTestResult* self);

}
