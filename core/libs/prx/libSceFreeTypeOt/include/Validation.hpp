#pragma once

#include "prx/libSceFreeType/include/GuestFreeType.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"

#include <cstdint>

extern "C" {

int APS5_VABI FT_OpenType_Validate_nid_postfix(FreeType::GuestFaceRec* face, std::uint32_t validationFlags,
                                               const std::uint8_t** baseTable, const std::uint8_t** gdefTable,
                                               const std::uint8_t** gposTable, const std::uint8_t** gsubTable,
                                               const std::uint8_t** jstfTable);
void APS5_VABI FT_OpenType_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table);
int APS5_VABI FT_TrueTypeGX_Validate_nid_postfix(FreeType::GuestFaceRec* face, std::uint32_t validationFlags,
                                                 const std::uint8_t** tables, std::uint32_t tableLength);
void APS5_VABI FT_TrueTypeGX_Free_nid_postfix(FreeType::GuestFaceRec* face, const std::uint8_t* table);

}
