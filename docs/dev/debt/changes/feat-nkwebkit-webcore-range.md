# libSceNKWebKit

## add Unknown function info

- [WebCore::Range](../../../core/libs/prx/libSceNKWebKit/src/Range.cpp) (libSceNKWebKit) - not compared with a console module. The 64-byte `Range`, 24-byte `RangeBoundaryPoint`, 88-byte `CharacterData`, and 24-byte `ExceptionOr<T>` layouts follow WebKit `c55364d`. Null, unmapped, unreadable, unwritable, or cyclic guest inputs call `GuestFault_nid_no_patch`; dropping a node's last reference throws because `Node::removedLastRef` is a stub. Eleven exports (`deleteContents`, `extractContents`, `cloneContents`, `insertNode`, `surroundContents`, `createContextualFragment`, `expand`, `text`, `absoluteTextRects`, `absoluteBoundingBox`, `absoluteBoundingRect`) remain `NotImplemented_nid_no_patch` pending DOM mutation, `DocumentFragment`, HTML parsing, `TextIterator`, and Layout.

## remove `_ZN7WebCore5Range10selectNodeERNS_4NodeE`

## remove `_ZN7WebCore5Range11setEndAfterERNS_4NodeE`

## remove `_ZN7WebCore5Range12setEndBeforeERNS_4NodeE`

## remove `_ZN7WebCore5Range13setStartAfterERNS_4NodeE`

## remove `_ZN7WebCore5Range14isPointInRangeERNS_4NodeEj`

## remove `_ZN7WebCore5Range14setStartBeforeERNS_4NodeE`

## remove `_ZN7WebCore5Range18selectNodeContentsERNS_4NodeE`

## remove `_ZN7WebCore5Range6createERNS_8DocumentE`

## remove `_ZN7WebCore5Range8collapseEb`

## remove `_ZN7WebCore5RangeD1Ev`

## remove `_ZN7WebCore5RangeD2Ev`

## remove `_ZNK7WebCore5Range10cloneRangeEv`

## remove `_ZNK7WebCore5Range11compareNodeERNS_4NodeE`

## remove `_ZNK7WebCore5Range12comparePointERNS_4NodeEj`

## remove `_ZNK7WebCore5Range14intersectsNodeERNS_4NodeE`

## remove `_ZNK7WebCore5Range8toStringEv`
