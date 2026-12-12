#include "prx/libSceFreeTypeOl/libSceFreeTypeOl.hpp"
#include "SceTypes.hpp"
#include "prx/libc/include/General.hpp"

extern "C" {

int APS5_VABI FT_Attach_Stream_nid_postfix(FreeType::GuestFaceRec* face, const FreeType::GuestOpenArgs* parameters) {
    return FreeTypeAttachStream_nid_no_patch(face, parameters);
}

void APS5_VABI sceFreeTypeOlDoneMemory_nid_no_patch(FreeType::GuestMemoryRec* memory) {
    FT_Done_Memory_nid_postfix(memory);
}
APS5_EXPORT("UTumVjeIQtg", sceFreeTypeOlDoneMemory_nid_no_patch);

}
