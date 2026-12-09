#include "exportcore.h"

#include "Helpers/process.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <system_error>

namespace pg
{
    namespace exporter
    {
        namespace
        {
            // A child's output as it came, ended by a newline: the lines after it start on their own
            void printOutput(const std::string& text)
            {
                std::cout << text;

                if (not text.empty() and text.back() != '\n')
                    std::cout << '\n';
            }

            // from renamed over to, replacing it: std::filesystem::rename does not replace a file on every Windows
            // libstdc++ (GCC 9's refuses an existing one)
            void replaceFile(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& error)
            {
#ifdef _WIN32
                if (MoveFileExW(from.wstring().c_str(), to.wstring().c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                    error.clear();
                else
                    error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
                std::filesystem::rename(from, to, error);
#endif
            }
        }

        void Steps::done(const std::string& what, const std::vector<std::string>& command)
        {
            const auto now = std::chrono::steady_clock::now();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
            last = now;

            if (not on)
                return;

            std::cout << prefix << ": " << what << " (" << ms << " ms)" << std::endl;

            if (not command.empty())
                std::cout << "    " << commandText(command) << std::endl;
        }

        std::string commandText(const std::vector<std::string>& command)
        {
            std::string text;

            for (const auto& arg : command)
            {
                const bool plain = not arg.empty() and std::all_of(arg.begin(), arg.end(), [](char c) {
                    return std::isalnum(static_cast<unsigned char>(c)) or std::string("_./=+:,@%-").find(c) != std::string::npos;
                });

                if (not text.empty())
                    text += ' ';

                if (plain)
                    text += arg;
                else
                {
                    // A quote inside closes the quoting, adds an escaped one and opens it again
                    text += '\'';

                    for (const char c : arg)
                        text += c == '\'' ? std::string("'\\''") : std::string(1, c);

                    text += '\'';
                }
            }

            return text;
        }

        std::vector<std::filesystem::path> depfileHeaders(const std::string& written)
        {
            // MinGW's g++ ends its lines with CRLF: read as LF
            std::string text = written;
            text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());

            // The first rule's words: a backslash before a space escapes it, before a newline continues the line
            std::vector<std::string> words;
            std::string word;

            auto endWord = [&]() {
                if (not word.empty())
                    words.push_back(word);

                word.clear();
            };

            for (size_t i = 0; i < text.size(); ++i)
            {
                const char c = text[i];

                if (c == '\\' and i + 1 < text.size() and (text[i + 1] == ' ' or text[i + 1] == '\n'))
                {
                    if (text[i + 1] == ' ')
                        word += ' ';
                    else
                        endWord();

                    ++i;
                }
                else if (c == '$' and i + 1 < text.size() and text[i + 1] == '$')
                {
                    word += '$';
                    ++i;
                }
                else if (c == '\n')
                    break;
                else if (c == ' ' or c == '\t')
                    endWord();
                else
                    word += c;
            }

            endWord();

            // Up to the word ending with ':' is the target; the source comes first after it
            std::vector<std::filesystem::path> headers;
            size_t i = 0;

            while (i < words.size() and words[i].back() != ':')
                ++i;

            for (i += 2; i < words.size(); ++i)
                headers.push_back(words[i]);

            return headers;
        }

        std::filesystem::path makeTempDir(const std::string& prefix)
        {
            static int n = 0;

            // create_directory is false when the path is there already: an old run's, never reused
            for (;;)
            {
                const auto dir = std::filesystem::temp_directory_path() / (prefix + std::to_string(getpid()) + "_" + std::to_string(n++));

                if (std::filesystem::create_directory(dir))
                    return dir;
            }
        }

        std::string reusableDirRefusal(const std::filesystem::path& dir, const std::string& marker, const std::string& flag)
        {
            std::error_code error;

            if (not std::filesystem::exists(dir, error))
                return "";

            if (not std::filesystem::is_directory(dir, error))
                return flag + " " + dir.string() + " is not a directory";

            if (std::filesystem::exists(dir / marker, error))
                return "";

            const bool empty = std::filesystem::is_empty(dir, error);

            if (error)
                return flag + " " + dir.string() + ": " + error.message();

            if (not empty)
                return flag + " " + dir.string() + " has other files in it: give a new or empty directory (an export would overwrite them)";

            return "";
        }

        void prepareReusableDir(const std::filesystem::path& dir, const std::vector<std::string>& files,
                                const std::string& marker, const std::string& note)
        {
            std::filesystem::create_directories(dir);

            // An earlier export's files would pass for this one's: a program read as this program, a source built
            for (const auto& name : files)
                std::filesystem::remove_all(dir / name);

            std::ofstream out(dir / marker, std::ios::trunc);
            out << note << "\n";

            if (not out)
                throw std::filesystem::filesystem_error("could not write", dir / marker, std::make_error_code(std::errc::io_error));
        }

        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::vector<std::filesystem::path>& headers, const std::string& message)
        {
            std::error_code error;
            const auto built = std::filesystem::last_write_time(exe, error);

            if (error)
                return message;

            auto newestLib = std::filesystem::file_time_type::min();

            for (const auto& lib : libs)
            {
                const auto time = std::filesystem::last_write_time(lib, error);

                if (error or time > built)
                    return message;

                newestLib = std::max(newestLib, time);
            }

            // A header edited since the libraries were built: the compile would see another layout than the
            // one it links with
            for (const auto& header : headers)
            {
                const auto time = std::filesystem::last_write_time(header, error);

                if (not error and time > newestLib)
                    return message;
            }

            return "";
        }

        std::filesystem::path runningExecutable(std::error_code& error)
        {
            error.clear();

#ifdef _WIN32
            std::wstring buffer(MAX_PATH, L'\0');

            for (;;)
            {
                const DWORD size = GetModuleFileNameW(nullptr, &buffer[0], static_cast<DWORD>(buffer.size()));

                if (size == 0)
                {
                    error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
                    return {};
                }

                if (size < buffer.size())
                    return std::filesystem::path(buffer.substr(0, size));

                buffer.resize(buffer.size() * 2);
            }
#else
            return std::filesystem::read_symlink("/proc/self/exe", error);
#endif
        }

        std::string runStep(const std::vector<std::string>& command, const std::string& what)
        {
            const auto result = process::run(command, {});

            if (result.code == 0)
                return "";

            printOutput(result.out);
            printOutput(result.err);

            return what + " exited with " + std::to_string(result.code);
        }

        std::string installFile(const std::filesystem::path& built, const std::filesystem::path& out)
        {
            const auto beside = std::filesystem::path(out.string() + ".pg_export_tmp");

            std::error_code error;
            std::filesystem::copy_file(built, beside, std::filesystem::copy_options::overwrite_existing, error);

            if (not error)
                replaceFile(beside, out, error);

            if (error)
            {
                std::error_code ignored;
                std::filesystem::remove(beside, ignored);

                return "could not write " + out.string() + ": " + error.message();
            }

            return "";
        }

        std::string installFolder(const std::filesystem::path& built, const std::filesystem::path& out)
        {
            const auto beside = std::filesystem::path(out.string() + ".pg_export_tmp");
            const auto old = std::filesystem::path(out.string() + ".pg_export_old");

            std::error_code error, ignored;

            // Left by an install that was stopped: never the user's
            std::filesystem::remove_all(beside, ignored);
            std::filesystem::remove_all(old, ignored);

            std::filesystem::copy(built, beside, std::filesystem::copy_options::recursive, error);

            if (error)
            {
                std::filesystem::remove_all(beside, ignored);
                return "could not write " + beside.string() + ": " + error.message();
            }

            const bool hadOne = std::filesystem::exists(out, ignored);

            if (hadOne)
            {
                std::filesystem::rename(out, old, error);

                if (error)
                {
                    std::filesystem::remove_all(beside, ignored);
                    return "could not move " + out.string() + " aside: " + error.message();
                }
            }

            std::filesystem::rename(beside, out, error);

            if (error)
            {
                // The old one back where it was
                if (hadOne)
                    std::filesystem::rename(old, out, ignored);

                std::filesystem::remove_all(beside, ignored);
                return "could not write " + out.string() + ": " + error.message();
            }

            std::filesystem::remove_all(old, ignored);
            return "";
        }
    }
}
