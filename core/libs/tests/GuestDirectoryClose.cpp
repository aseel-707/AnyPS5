#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/General.hpp"
#include "prx/libkernel/File/include/File.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libkernel/File/include/FileFlags.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

static void Check(bool value, int line) {
    if (!value) {
        std::fprintf(stderr, "Directory close check failed at line %d\n", line);
        std::abort();
    }
}
#define Require(value) Check((value), __LINE__)

static constexpr int ErrorEinval = static_cast<int>(0x80020016u);

static void VerifyCloseReuse(const std::filesystem::path& root, const char* scenario,
                             bool useUnderscoreClose) {
    const auto directoryPath = root / scenario;
    Require(std::filesystem::create_directory(directoryPath));
    const auto filePath = directoryPath / "entry.txt";
    {
        std::ofstream file(filePath, std::ios::binary);
        Require(file.is_open());
        file << "entry";
        Require(static_cast<bool>(file));
    }

    const std::string guestDirectory = std::string("/directory-close/") + scenario;
    const std::string guestFile = guestDirectory + "/entry.txt";
    const int directory = sceKernelOpen(guestDirectory.c_str(),
        SCE_KERNEL_O_RDONLY | SCE_KERNEL_O_DIRECTORY, 0);
    Require(directory >= 0);
    Require((useUnderscoreClose ? _close_nid_postfix(directory) : close_nid_postfix(directory)) == 0);
    Require((useUnderscoreClose ? _close_nid_postfix(directory) : close_nid_postfix(directory)) == -1);

    const int file = sceKernelOpen(guestFile.c_str(), SCE_KERNEL_O_RDONLY, 0);
    Require(file >= 0);
    Require(file == directory);

    std::array<char, 256> entries{};
    Require(sceKernelGetdents(file, entries.data(), static_cast<int>(entries.size())) == ErrorEinval);
    Require((useUnderscoreClose ? _close_nid_postfix(file) : close_nid_postfix(file)) == 0);
}

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("anyps5-directory-close-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Require(std::filesystem::create_directory(root));
    AddPathAlias_nid_no_patch("/directory-close", root.string().c_str());

    VerifyCloseReuse(root, "close", false);
    VerifyCloseReuse(root, "underscore-close", true);

    RemovePathAlias_nid_no_patch("/directory-close");
    std::filesystem::remove_all(root);
}
