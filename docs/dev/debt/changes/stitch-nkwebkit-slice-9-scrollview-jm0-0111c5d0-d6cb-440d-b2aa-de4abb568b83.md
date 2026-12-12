# libSceNKWebKit

## add Unknown function info

- [WebCore::ScrollView](../../../core/libs/prx/libSceNKWebKit/src/ScrollView.cpp) (libSceNKWebKit) - console ABI and full object layout are unverified. The 34 implemented exports keep thread-safe host per-instance state keyed by `ScrollView*` (with `_ZThn64_` adjusting `ScrollableArea*` by -64 bytes) rather than writing unverified guest struct offsets, so they do not mirror [FieldGetters.cpp](../../../core/libs/prx/libSceNKWebKit/src/FieldGetters.cpp) raw reads at `0xd8`/`0xe0`. Null, unmapped, read-only or underflowing guest pointers fault via `GuestFault_nid_no_patch`. `paint`, `contentsToScreen`, `addChild`, `removeChild`, `show`, `hide` and `setParentVisible` remain `NotImplemented_nid_no_patch` until Paint, HostWindow and Widget hierarchy subsystems exist. Closes when: compared with a console module and Widget/HostWindow/Paint subsystems are implemented.

## remove `_ZN7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE`

## remove `_ZN7WebCore10ScrollView17setScrollbarModesENS_13ScrollbarModeES1_bb`

## remove `_ZN7WebCore10ScrollView17setUseFixedLayoutEb`

## remove `_ZN7WebCore10ScrollView18setFixedLayoutSizeERKNS_7IntSizeE`

## remove `_ZN7WebCore10ScrollView20setCanHaveScrollbarsEb`

## remove `_ZN7WebCore10ScrollView21setExposedContentRectERKNS_9FloatRectE`

## remove `_ZN7WebCore10ScrollView23setPaintsEntireContentsEb`

## remove `_ZN7WebCore10ScrollView23setScrollbarsSuppressedEbb`

## remove `_ZN7WebCore10ScrollView24setUnobscuredContentSizeERKNS_9FloatSizeE`

## remove `_ZN7WebCore10ScrollView36scrollOffsetChangedViaPlatformWidgetERKNS_8IntPointES3_`

## remove `_ZNK7WebCore10ScrollView10layoutSizeEv`

## remove `_ZNK7WebCore10ScrollView14scrollbarModesERNS_13ScrollbarModeES2_`

## remove `_ZNK7WebCore10ScrollView14useFixedLayoutEv`

## remove `_ZNK7WebCore10ScrollView16contentsToWindowERKNS_7IntRectE`

## remove `_ZNK7WebCore10ScrollView16contentsToWindowERKNS_8IntPointE`

## remove `_ZNK7WebCore10ScrollView16windowToContentsERKNS_7IntRectE`

## remove `_ZNK7WebCore10ScrollView16windowToContentsERKNS_8IntPointE`

## remove `_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_10FloatPointE`

## remove `_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_7IntRectE`

## remove `_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_8IntPointE`

## remove `_ZNK7WebCore10ScrollView18contentsToRootViewERKNS_9FloatRectE`

## remove `_ZNK7WebCore10ScrollView18exposedContentRectEv`

## remove `_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_10FloatPointE`

## remove `_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_7IntRectE`

## remove `_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_8IntPointE`

## remove `_ZNK7WebCore10ScrollView18rootViewToContentsERKNS_9FloatRectE`

## remove `_ZNK7WebCore10ScrollView21unobscuredContentRectENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE`

## remove `_ZNK7WebCore10ScrollView21unobscuredContentSizeEv`

## remove `_ZNK7WebCore10ScrollView22contentsScrollPositionEv`

## remove `_ZNK7WebCore10ScrollView23rootViewToTotalContentsERKNS_8IntPointE`

## remove `_ZNK7WebCore10ScrollView29unobscuredContentRectInternalENS_14ScrollableArea36VisibleContentRectIncludesScrollbarsE`

## remove `_ZNK7WebCore10ScrollView42documentScrollPositionRelativeToViewOriginEv`

## remove `_ZThn64_N7WebCore10ScrollView15setScrollOffsetERKNS_8IntPointE`
