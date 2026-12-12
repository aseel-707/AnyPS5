#pragma once

#include "prx/libSceFios2/include/Types.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Fios {

struct MountedArchive;

struct ArchiveFileRef {
    std::shared_ptr<MountedArchive> archive;
    std::size_t entryIndex = 0;
};

struct ArchiveLookup {
    bool found = false;
    bool isDirectory = false;
    SceFiosStat stat{};
    std::shared_ptr<ArchiveFileRef> file;
};

ArchiveLookup LookupArchivePath(const std::string& path);
bool ListArchiveDirectory(const std::string& path, const std::vector<std::string>& hostNames, std::vector<std::string>& names);
std::int64_t ReadArchiveFile(const ArchiveFileRef& ref, void* guestBuffer, std::uint64_t length, std::int64_t offset);
SceFiosStat StatArchiveFile(const ArchiveFileRef& ref);
void ClearAllArchives();

} // namespace Fios
