#pragma once

#include "prx/libc/include/general/VabiMacros.hpp"
#include <cstdarg>
#include <cstdint>

namespace Icu {

#ifdef _WIN32
using TraceVaList = __builtin_sysv_va_list;
#else
using TraceVaList = std::va_list;
#endif

using TraceEntry = void (APS5_VABI*)(const void* context, std::int32_t fnNumber);
using TraceExit = void (APS5_VABI*)(const void* context, std::int32_t fnNumber, const char* fmt, TraceVaList args);
using TraceData = void (APS5_VABI*)(const void* context, std::int32_t fnNumber, std::int32_t level, const char* fmt, TraceVaList args);

} // namespace Icu

extern "C" {

void APS5_VABI utrace_setLevel_nid_postfix(std::int32_t traceLevel);
std::int32_t APS5_VABI utrace_getLevel_nid_postfix();
void APS5_VABI utrace_setFunctions_nid_postfix(const void* context, Icu::TraceEntry e, Icu::TraceExit x, Icu::TraceData d);
void APS5_VABI utrace_getFunctions_nid_postfix(const void** context, Icu::TraceEntry* e, Icu::TraceExit* x, Icu::TraceData* d);
void APS5_VABI utrace_entry_nid_postfix(std::int32_t fnNumber);
void APS5_VABI utrace_exit_nid_postfix(std::int32_t fnNumber, std::int32_t returnType, ...);
void APS5_VABI utrace_data_nid_postfix(std::int32_t fnNumber, std::int32_t level, const char* fmt, ...);
std::int32_t APS5_VABI utrace_vformat_nid_postfix(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, Icu::TraceVaList args);
std::int32_t APS5_VABI utrace_format_nid_postfix(char* outBuf, std::int32_t capacity, std::int32_t indent, const char* fmt, ...);
const char* APS5_VABI utrace_functionName_nid_postfix(std::int32_t fnNumber);

}
