#include "stdafx.h"

#include "filebackend.h"

#include <algorithm>
#include <fstream>
#include <filesystem>
#include <iterator>
namespace fs = std::filesystem;

namespace pg
{
    namespace
    {
        std::unique_ptr<FileBackend>& installed()
        {
            static std::unique_ptr<FileBackend> backend;
            return backend;
        }
    }

    bool DesktopFileBackend::exists(const std::string& path)
    {
        std::error_code ec;
        return fs::exists(fs::path{path}, ec);
    }

    bool DesktopFileBackend::isFolder(const std::string& path)
    {
        std::error_code ec;
        return fs::is_directory(fs::path{path}, ec);
    }

    std::optional<std::string> DesktopFileBackend::read(const std::string& path)
    {
        std::error_code ec;

        if (not fs::is_regular_file(fs::path{path}, ec))
            return std::nullopt;

        std::ifstream file(path, std::ios::in | std::ios::binary);

        if (not file.is_open())
            return std::nullopt;

        // A sized read, in one go: the size first, then the bytes
        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        file.seekg(0, std::ios::beg);

        if (size >= 0 and file)
        {
            std::string bytes(static_cast<std::size_t>(size), '\0');

            file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));

            // All of it and nothing after; a file that grew or shrank since it was measured is read again below
            if (file and file.peek() == std::ifstream::traits_type::eof())
                return bytes;
        }

        // No size to read by (a stream that cannot seek), or not the size measured: byte by byte
        file.clear();
        file.seekg(0, std::ios::beg);

        return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }

    std::vector<std::string> DesktopFileBackend::list(const std::string& folder, bool recursive)
    {
        std::vector<std::string> result;
        std::error_code ec;

        if (not fs::is_directory(fs::path{folder}, ec))
            return result;

        // Join by hand so the entries read folder + "/" + name whatever the platform separator is
        auto prefix = folder;
        if (not prefix.empty() and prefix.back() != '/')
            prefix += "/";

        if (recursive)
        {
            for (fs::recursive_directory_iterator it(fs::path{folder}, ec), end; not ec and it != end; it.increment(ec))
            {
                std::error_code fileEc;

                if (it->is_directory(fileEc))
                    continue;

                result.push_back(prefix + fs::relative(it->path(), fs::path{folder}).generic_string());
            }
        }
        else
        {
            for (fs::directory_iterator it(fs::path{folder}, ec), end; not ec and it != end; it.increment(ec))
                result.push_back(prefix + it->path().filename().generic_string());
        }

        std::sort(result.begin(), result.end());

        return result;
    }

    bool DesktopFileBackend::write(const std::string& path, std::string_view data, WriteMode mode)
    {
        try
        {
            auto flags = std::ios::out | std::ios::binary;

            if (mode == WriteMode::Append)
                flags |= std::ios::app;

            std::ofstream file(path, flags);

            if (not file)
                return false;

            file.write(data.data(), static_cast<std::streamsize>(data.size()));

            return static_cast<bool>(file);
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    bool DesktopFileBackend::makeFolder(const std::string& path)
    {
        std::error_code ec;

        fs::create_directories(fs::path{path}, ec);

        return not ec and fs::is_directory(fs::path{path}, ec);
    }

    bool DesktopFileBackend::remove(const std::string& path)
    {
        std::error_code ec;

        if (not fs::exists(fs::path{path}, ec))
            return false;

        fs::remove_all(fs::path{path}, ec);

        return not ec;
    }

    bool DesktopFileBackend::copy(const std::string& from, const std::string& to)
    {
        std::error_code ec;

        fs::copy_file(fs::path{from}, fs::path{to}, fs::copy_options::overwrite_existing, ec);

        return not ec;
    }

    FileBackend& fileBackend()
    {
        auto& backend = installed();

        if (not backend)
            backend = std::make_unique<DesktopFileBackend>();

        return *backend;
    }

    void setFileBackend(std::unique_ptr<FileBackend> backend)
    {
        installed() = std::move(backend);
    }

    bool isAbsolutePath(const std::string& path)
    {
        if (path.empty())
            return false;

        if (path[0] == '/' or path[0] == '\\')
            return true;

        // A drive letter: "C:/x" or "C:\x"
        return path.size() >= 3 and path[1] == ':' and path[0] != ':' and (path[2] == '/' or path[2] == '\\');
    }
}
