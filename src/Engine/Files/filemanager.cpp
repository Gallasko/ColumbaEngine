#include "stdafx.h"

#include "filemanager.h"
#include "filebackend.h"

#include <stdexcept>
#include <iostream>
#include <sstream>
#include <filesystem>
namespace fs = std::filesystem;

#include "../logger.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace pg
{
    namespace
    {
        static constexpr char const * DOM = "File Manager";

        // The text of a file: its lines joined with "\n", no trailing newline
        TextFile openTxtFile(const std::string& filename) noexcept
        {
            LOG_THIS(DOM);

            try
            {
                auto bytes = fileBackend().read(filename);

                if (not bytes)
                {
                    LOG_INFO(DOM, "Couldn't open file '" << filename << "' : File doesn't exist.");
                    return TextFile{filename, ""};
                }

                LOG_INFO(DOM, "Reading file '" << filename << "'");

#ifdef _WIN32
                // Text mode folded "\r\n" to "\n" on Windows, the backend reads raw bytes
                {
                    std::string folded;
                    folded.reserve(bytes->size());

                    for (std::size_t i = 0; i < bytes->size(); ++i)
                    {
                        if ((*bytes)[i] == '\r' and i + 1 < bytes->size() and (*bytes)[i + 1] == '\n')
                            continue;

                        folded += (*bytes)[i];
                    }

                    *bytes = std::move(folded);
                }
#endif

                std::istringstream stream(*bytes);

                std::string temp;
                std::string buffer;
                bool firstLine = false;

                while (std::getline(stream, buffer))
                {
                    if (firstLine)
                        temp += "\n";
                    else
                        firstLine = true;

                    temp += buffer;
                }

                return TextFile{filename, temp};
            }
            catch (const std::exception& e)
            {
                LOG_INFO(DOM, "Couldn't open file '" << filename << "' : " << e.what());

                return TextFile{filename, ""};
            }
        }
    }

    TextFile FileAccessor::openTextFile(const std::string& filepath) noexcept
    {
        LOG_THIS(DOM);

        return openTxtFile(filepath);
    }

    std::vector<TextFile> FileAccessor::openTextFolder(const std::string& foldername, bool recursive) noexcept
    {
        LOG_THIS(DOM);

        std::vector<TextFile> folder;

        try
        {
            if (not fileBackend().exists(foldername))
            {
                LOG_INFO(DOM, "Couldn't open folder '" << foldername << "' : Folder doesn't exist.");
                return folder;
            }

            LOG_INFO(DOM, "Opening folder '" << foldername << "'");

            for (const auto& path : fileBackend().list(foldername, recursive))
            {
                LOG_INFO(DOM, "Opening file '" << path << "'");

                folder.push_back(openTextFile(path));
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(DOM, e.what());
        }

        return folder;
    }

    namespace
    {
        // Text mode wrote "\n" as "\r\n" on Windows, the backend writes raw bytes: the text a write or an append hands over
        std::string textModeBytes(const std::string& data)
        {
#ifdef _WIN32
            std::string text;
            text.reserve(data.size());

            for (char c : data)
            {
                if (c == '\n')
                    text += '\r';

                text += c;
            }

            return text;
#else
            return data;
#endif
        }
    }

    bool FileAccessor::appendToFile(const std::string& filepath, const std::string& data) noexcept
    {
        try { return fileBackend().write(filepath, textModeBytes(data), WriteMode::Append); } catch (...) { return false; }
    }

    bool FileAccessor::writeToFile(const TextFile& file, const std::string& data, bool /*truncate*/) noexcept
    {
        LOG_THIS(DOM);

        // Both values opened the file with out, which truncates: Append is only reached through appendToFile
        try
        {
            const std::string out = textModeBytes(data);

            if (not fileBackend().write(file.filepath, out, WriteMode::Truncate))
            {
                LOG_WARNING(DOM, "Couldn't open file '" << file.filepath << "' : File is unaccessible");
                return false;
            }
        }
        catch (const std::exception& e)
        {
            LOG_ERROR(DOM, e.what());
            return false;
        }

        return true;
    }

    bool FileAccessor::exists(const std::string& filepath) noexcept
    {
        try { return fileBackend().exists(filepath); } catch (...) { return false; }
    }

    /**
     * @brief Universal file accessor over the installed file backend
     *
     * The backend decides where a file comes from (the system files, or the bundled ones on Android).
     * A file that does not exist reads as an empty text, with the path kept so the user can write there.
     *
     * @param filepath Path to the file to be accessed
     * @return TextFile Structure representing the accessed file (path and contents)
     */
    TextFile UniversalFileAccessor::openTextFile(const std::string& filepath) noexcept
    {
        LOG_THIS(DOM);

        return FileAccessor::openTextFile(filepath);
    }

    std::vector<TextFile> UniversalFileAccessor::openTextFolder(const std::string& foldername) noexcept
    {
        LOG_THIS(DOM);

        return FileAccessor::openTextFolder(foldername);
    }

    bool UniversalFileAccessor::appendToFile(const std::string& filepath, const std::string& data) noexcept
    {
        return FileAccessor::appendToFile(filepath, data);
    }

    bool UniversalFileAccessor::writeToFile(const TextFile& file, const std::string& data, bool truncate) noexcept
    {
        return FileAccessor::writeToFile(file, data, truncate);
    }

    std::string UniversalFileAccessor::getFileName(const TextFile& file) noexcept
    {
        LOG_THIS(DOM);

        fs::path p {file.filepath};

        return p.filename().string();
    }

    std::string UniversalFileAccessor::getFoldername(const TextFile& file) noexcept
    {
        LOG_THIS(DOM);

        fs::path p {file.filepath};

        return p.relative_path().remove_filename().string();
    }

    std::string UniversalFileAccessor::getRelativePath(const TextFile& file) noexcept
    {
        LOG_THIS(DOM);

        return file.filepath;
    }

    bool UniversalFileAccessor::exists(const std::string& filepath) noexcept
    {
        LOG_THIS(DOM);

        return FileAccessor::exists(filepath);
    }

    bool UniversalFileAccessor::isFolder(const std::string& path) noexcept
    {
        try { return fileBackend().isFolder(path); } catch (...) { return false; }
    }

    std::optional<std::string> UniversalFileAccessor::readBytes(const std::string& filepath) noexcept
    {
        try { return fileBackend().read(filepath); } catch (...) { return std::nullopt; }
    }

    std::vector<std::string> UniversalFileAccessor::listFolder(const std::string& foldername, bool recursive) noexcept
    {
        try { return fileBackend().list(foldername, recursive); } catch (...) { return {}; }
    }

    bool UniversalFileAccessor::makeFolder(const std::string& path) noexcept
    {
        try { return fileBackend().makeFolder(path); } catch (...) { return false; }
    }

    bool UniversalFileAccessor::remove(const std::string& path) noexcept
    {
        try { return fileBackend().remove(path); } catch (...) { return false; }
    }

    bool UniversalFileAccessor::copy(const std::string& from, const std::string& to) noexcept
    {
        try { return fileBackend().copy(from, to); } catch (...) { return false; }
    }
}
