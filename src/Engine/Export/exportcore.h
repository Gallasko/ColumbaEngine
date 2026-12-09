#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace pg
{
    /**
     * What every exporter does whatever its platform: the steps it prints, the folders it reuses, the stale
     * check against the libraries it links, a child run as one step, and the install of what it wrote.
     * Shared by PgCompilerBootstrap --export and columba --export-web.
     */
    namespace exporter
    {
        // --verbose: one line for each step of an export once it ended, with its time, and under it the
        // command it ran. Silent when off. Lines start with "<prefix>: "
        class Steps
        {
        public:
            explicit Steps(bool on = false, std::string prefix = "export") : on(on), prefix(std::move(prefix)) {}

            // The time is since the step before (or since this was made, for the first)
            void done(const std::string& what, const std::vector<std::string>& command = {});

        private:
            bool on;
            std::string prefix;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
        };

        // A command line as a shell would take it back: an argument with a space or a quote is single-quoted
        std::string commandText(const std::vector<std::string>& command);

        // The headers a depfile (a make rule, as -MMD writes it) lists: its prerequisites after the first, the source
        std::vector<std::filesystem::path> depfileHeaders(const std::string& text);

        // A fresh temporary directory, temp_directory_path()/"<prefix><pid>_<n>"
        std::filesystem::path makeTempDir(const std::string& prefix = "pg_export_");

        // "" when dir can take an export's files (missing, empty, or holding `marker`: an earlier export's),
        // otherwise why not, starting with "<flag> <dir>". A directory with other files is refused: the export
        // would overwrite them
        std::string reusableDirRefusal(const std::filesystem::path& dir, const std::string& marker, const std::string& flag);

        // Creates dir, removes each of `files` an earlier export left in it (a file or a folder), and writes
        // `marker` holding `note`. Throws std::filesystem::filesystem_error
        void prepareReusableDir(const std::filesystem::path& dir, const std::vector<std::string>& files,
                                const std::string& marker, const std::string& note);

        // "" when exe is newer than every lib and every one of headers is older than the newest lib; otherwise
        // `message`. A lib missing is stale
        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::vector<std::filesystem::path>& headers, const std::string& message);

        // The path of the executable running this, or an empty path and `error` set
        std::filesystem::path runningExecutable(std::error_code& error);

        // Runs command; "" when it exited 0, otherwise its output printed and "<what> exited with <code>"
        std::string runStep(const std::vector<std::string>& command, const std::string& what);

        // built copied beside out (<out>.pg_export_tmp) and renamed over it: out is the old file or the new
        // one, never half of one. "" or what failed
        std::string installFile(const std::filesystem::path& built, const std::filesystem::path& out);

        // The folder built copied to <out>.pg_export_tmp, out renamed to <out>.pg_export_old, the copy renamed
        // to out, the old one removed. On any failure out is as it was. "" or what failed
        std::string installFolder(const std::filesystem::path& built, const std::filesystem::path& out);
    }
}
