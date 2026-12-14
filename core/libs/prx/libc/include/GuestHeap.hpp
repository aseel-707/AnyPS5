#ifndef CORE_LIBS_PRX_LIBC_INCLUDE_GUESTHEAP_HPP
#define CORE_LIBS_PRX_LIBC_INCLUDE_GUESTHEAP_HPP

#include <cstddef>

namespace GuestHeap {

extern "C" {

std::size_t GuestHeapUsableSize_nid_postfix(const void* pointer);
void* GuestHeapAllocate_nid_postfix(std::size_t bytes);
void GuestHeapFree_nid_postfix(void* pointer);
bool GuestHeapDeferFree_nid_no_patch(void* pointer) noexcept;
void GuestHeapFillAndFree_nid_no_patch(void* pointer, int fill);
void* GuestHeapReallocate_nid_postfix(void* pointer, std::size_t bytes);
void* GuestHeapAlign_nid_postfix(std::size_t alignment, std::size_t bytes);
void* GuestHeapRealign_nid_postfix(void* pointer, std::size_t bytes, std::size_t alignment);
void* GuestHeapAlignForGpu_nid_postfix(std::size_t alignment, std::size_t bytes);
int GuestHeapStatsFast_nid_postfix(void* stats);
void GuestHeapSetFreeObserver_nid_no_patch(void (*observer)(const void*)) noexcept;
void GuestHeapSetResizeObserver_nid_no_patch(void (*observer)(const void*, std::size_t, std::size_t)) noexcept;
void GuestHeapSetResizePrepareObserver_nid_no_patch(void (*observer)(const void*)) noexcept;

}

}

#endif
