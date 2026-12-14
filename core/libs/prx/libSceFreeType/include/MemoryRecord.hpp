#pragma once

#include "SceTypes.hpp"
#include "prx/libSceFreeType/include/GuestList.hpp"
#include <cstdint>

extern "C" {

FreeType::GuestMemoryRec* APS5_VABI FT_New_Memory_nid_postfix();
void APS5_VABI FT_Done_Memory_nid_postfix(FreeType::GuestMemoryRec* memory);
FreeType::GuestMemoryRec* FreeTypeNewMemoryRecord_nid_no_patch();
void FreeTypeDoneMemoryRecord_nid_no_patch(FreeType::GuestMemoryRec* memory, const char* func);

}
