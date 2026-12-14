#include "prx/libSceFreeType/include/MemoryRecord.hpp"

extern "C" FreeType::GuestMemoryRec* APS5_VABI FT_New_Memory_nid_postfix() {
    return FreeTypeNewMemoryRecord_nid_no_patch();
}

extern "C" void APS5_VABI FT_Done_Memory_nid_postfix(FreeType::GuestMemoryRec* memory) {
    FreeTypeDoneMemoryRecord_nid_no_patch(memory, "FT_Done_Memory");
}
