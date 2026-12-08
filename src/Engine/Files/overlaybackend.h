#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>

#include "filebackend.h"

namespace pg
{
    // Reads one bundled file by its relative path (no value when it cannot be read)
    using BundleReader = std::function<std::optional<std::string>(const std::string& relativePath)>;

    // Drops "./", collapses "//", resolves "..", turns "\" into "/". An absolute path is returned as it is.
    std::string normalizeRelativePath(const std::string& path);

    // The current directory first, then a bundle found through its index (the files shipped with the app).
    // Writes, makeFolder and remove touch the current directory only; absolute paths go straight to the OS.
    class OverlayFileBackend : public FileBackend
    {
    public:
        // indexText: the content of pg-assets.index, one relative path per line
        OverlayFileBackend(const std::string& indexText, BundleReader reader);

        bool exists(const std::string& path) override;
        bool isFolder(const std::string& path) override;
        std::optional<std::string> read(const std::string& path) override;
        std::vector<std::string> list(const std::string& folder, bool recursive) override;
        bool write(const std::string& path, std::string_view data, WriteMode mode) override;
        bool makeFolder(const std::string& path) override;
        bool remove(const std::string& path) override;
        bool copy(const std::string& from, const std::string& to) override;

    private:
        bool bundledFile(const std::string& normalized) const;
        bool bundledFolder(const std::string& normalized) const;
        bool makeParents(const std::string& normalized);

        DesktopFileBackend desktop;
        BundleReader reader;
        std::set<std::string> files;    // the index, normalized
    };
}
