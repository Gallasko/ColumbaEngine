#pragma once

#include <filesystem>
#include <string>

namespace pg
{
    // The folder written as a gzip'd ustar archive whose entries start with "<rootName>/": directories 0755, files
    // 0644, the file named `executable` (relative to folder) 0755, mtime 0, owner root. The entries are sorted, a
    // directory before its contents, so the same folder gives the same archive. "" or what failed. Uses zlib's
    // gzopen and gzwrite
    std::string writeTarGz(const std::filesystem::path& folder, const std::string& rootName, const std::filesystem::path& archive,
                           const std::string& executable);
}
