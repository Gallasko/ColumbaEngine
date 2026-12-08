#pragma once

#include <optional>
#include <vector>
#include <string>

// TODO add all helper function for file in here
// TODO Manage binary files
namespace pg
{
    struct DropFileEvent
    {
        std::string filepath;
    };

    struct TextFile
    {
        std::string filepath;
        std::string data;
    };

    class FileAccessor
    {
    public:
        static TextFile openTextFile(const std::string& filepath) noexcept;
        static std::vector<TextFile> openTextFolder(const std::string& foldername, bool recursive = false) noexcept;

        static bool writeToFile(const TextFile& file, const std::string& data, bool truncate = false) noexcept;
        // The data added at the end of the file (made when missing), in the text mode writeToFile uses
        static bool appendToFile(const std::string& filepath, const std::string& data) noexcept;

        static bool exists(const std::string& filepath) noexcept;
    };

    class UniversalFileAccessor
    {
    public:
        static TextFile openTextFile(const std::string& filepath) noexcept;
        static std::vector<TextFile> openTextFolder(const std::string& foldername) noexcept;

        static bool writeToFile(const TextFile& file, const std::string& data, bool truncate = false) noexcept;
        // The data added at the end of the file (made when missing), in the text mode writeToFile uses
        static bool appendToFile(const std::string& filepath, const std::string& data) noexcept;

        static std::string getFileName(const TextFile& file) noexcept;
        static std::string getFoldername(const TextFile& file) noexcept;
        static std::string getRelativePath(const TextFile& file) noexcept;

        static bool exists(const std::string& filepath) noexcept;
        static bool isFolder(const std::string& path) noexcept;

        // The raw bytes of a file, nullopt when it can't be read
        static std::optional<std::string> readBytes(const std::string& filepath) noexcept;
        // Non-recursive: the files and folders in it; recursive: every file under it. Sorted.
        static std::vector<std::string> listFolder(const std::string& foldername, bool recursive = false) noexcept;
        static bool makeFolder(const std::string& path) noexcept;
        static bool remove(const std::string& path) noexcept;
        static bool copy(const std::string& from, const std::string& to) noexcept;
    };
}