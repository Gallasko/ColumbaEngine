#include "stdafx.h"

#include "enginepaths.h"

#include <filesystem>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#endif

namespace pg
{
    namespace
    {
        namespace fs = std::filesystem;

        std::string& rootStorage()
        {
            static std::string root;
            return root;
        }

        bool holdsEngineFiles(const std::string& folder, const std::string& marker)
        {
            if (folder.empty())
                return false;

            std::error_code error;

            if (not marker.empty() and not fs::is_regular_file(fs::path(folder) / marker, error))
                return false;

            return fs::is_regular_file(fs::path(folder) / "res" / "logManager.pg", error) and fs::is_directory(fs::path(folder) / "shader", error);
        }

        std::string withSlash(std::string folder)
        {
            if (not folder.empty() and folder.back() != '/' and folder.back() != '\\')
                folder += '/';

            return folder;
        }
    }

    void setEngineRoot(const std::string& root)
    {
        rootStorage() = withSlash(root);
    }

    const std::string& engineRoot()
    {
        return rootStorage();
    }

    std::string enginePath(const std::string& relative)
    {
        return rootStorage() + relative;
    }

    std::string findEngineRoot(const std::string& exeDir, const std::string& cwd, const std::string& marker)
    {
        for (const auto& folder : {exeDir, cwd})
        {
            if (holdsEngineFiles(folder, marker))
            {
                std::error_code error;
                auto absolute = fs::absolute(folder, error);

                return withSlash(error ? folder : absolute.string());
            }
        }

        return "";
    }

    std::string executableDir()
    {
#ifdef _WIN32
        wchar_t buffer[MAX_PATH];
        auto size = GetModuleFileNameW(nullptr, buffer, MAX_PATH);

        if (size == 0 or size == MAX_PATH)
            return "";

        return fs::path(std::wstring(buffer, size)).parent_path().string();
#elif defined(__linux__)
        std::error_code error;
        auto self = fs::read_symlink("/proc/self/exe", error);

        if (error)
            return "";

        return self.parent_path().string();
#else
        return "";
#endif
    }
}
