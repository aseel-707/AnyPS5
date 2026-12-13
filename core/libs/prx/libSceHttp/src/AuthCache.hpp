#ifndef CORE_LIBS_PRX_LIBSCEHTTP_SRC_AUTHCACHE_HPP
#define CORE_LIBS_PRX_LIBSCEHTTP_SRC_AUTHCACHE_HPP

#include <cstddef>

void ClearHttpAuthCache(int contextId);
void RemoveHttpAuthCache(int contextId);
int ExportHttpAuthCache(int contextId, void* buffer, std::size_t size, std::size_t* requiredSize);
int ImportHttpAuthCache(int contextId, const void* buffer, std::size_t size);

#endif
