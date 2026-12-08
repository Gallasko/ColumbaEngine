#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pg
{
    enum class WriteMode { Truncate, Append };

    class FileBackend
    {
    public:
        virtual ~FileBackend() = default;

        virtual bool exists(const std::string& path) = 0;
        virtual bool isFolder(const std::string& path) = 0;
        virtual std::optional<std::string> read(const std::string& path) = 0;
        // Non-recursive: the files and folders directly in `folder`; recursive: every file under it.
        // Each as folder + "/" + name, sorted; empty when the folder is missing.
        virtual std::vector<std::string> list(const std::string& folder, bool recursive) = 0;
        virtual bool write(const std::string& path, std::string_view data, WriteMode mode) = 0;
        virtual bool makeFolder(const std::string& path) = 0;   // with its parents
        virtual bool remove(const std::string& path) = 0;       // a file, or a folder and all in it
        virtual bool copy(const std::string& from, const std::string& to) = 0;  // `from` may be bundled
    };

    // Plain files, relative paths from the current directory
    class DesktopFileBackend : public FileBackend
    {
    public:
        bool exists(const std::string& path) override;
        bool isFolder(const std::string& path) override;
        std::optional<std::string> read(const std::string& path) override;
        std::vector<std::string> list(const std::string& folder, bool recursive) override;
        bool write(const std::string& path, std::string_view data, WriteMode mode) override;
        bool makeFolder(const std::string& path) override;
        bool remove(const std::string& path) override;
        bool copy(const std::string& from, const std::string& to) override;
    };

    FileBackend& fileBackend();
    void setFileBackend(std::unique_ptr<FileBackend> backend);  // nullptr puts a DesktopFileBackend back

    bool isAbsolutePath(const std::string& path);   // "/x", "C:/x", "C:\\x", "\\\\server\\x"
}
