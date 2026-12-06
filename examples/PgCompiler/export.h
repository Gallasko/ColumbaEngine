#pragma once

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include <chrono>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace pg
{
    /**
     * PgCompilerBootstrap --export <out> script.pg: the compiled program embedded in a standalone
     * executable. The bytes go in a generated payload.cpp whose main calls pg::host::runExported; it is
     * compiled and linked with the toolchain CMake recorded for this build tree
     * (${CMAKE_BINARY_DIR}/export/pg_export_toolchain.h), against PgScriptHost and ColumbaEngineMinimal.
     */
    namespace exporter
    {
        // --verbose: one line for each step of an export once it ended, with its time, and under it the
        // command it ran. Silent when off
        class Steps
        {
        public:
            explicit Steps(bool on = false) : on(on) {}

            // The time is since the step before (or since this was made, for the first)
            void done(const std::string& what, const std::vector<std::string>& command = {});

        private:
            bool on;
            std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
        };

        struct Request
        {
            std::string script;                  // as given: getArg(1) of the executable
            std::string output;
            VmOptimizationLevel level;
            std::filesystem::path dir;           // the temporary directory: program.pgc and natives.sz are in it
            std::vector<NativeOutcome> outcomes; // vm.nativeOutcomes
            std::vector<std::pair<std::string, std::string>> modulesFromBytecode; // vm.modulesFromBytecode
            bool keepDir = false;                // --temp: dir is the user's, never removed
            Steps* steps = nullptr;              // --verbose
        };

        // A fresh temporary directory, temp_directory_path()/"pg_export_<pid>_<n>"
        std::filesystem::path makeTempDir();

        // --temp <dir>: "" when dir can take an export's files (missing, empty, or an earlier --temp of an
        // export), otherwise why not. A directory with other files is refused: the export would overwrite them
        std::string tempDirRefusal(const std::filesystem::path& dir);

        // Creates dir, removes the files an earlier export left in it and marks it as an export's (.pg_export).
        // Throws std::filesystem::filesystem_error
        void prepareTempDir(const std::filesystem::path& dir);

        // A command line as a shell would take it back: an argument with a space or a quote is single-quoted
        std::string commandText(const std::vector<std::string>& command);

        // payload.cpp's text: the bytes as an array, the script as an escaped C++ literal, the compiled outcomes
        // as its ExportedNative list, and a main that returns pg::host::runExported(...)
        std::string payloadSource(const std::vector<char>& bytecode, const std::string& script,
                                  VmOptimizationLevel level, const std::vector<NativeOutcome>& outcomes);

        // The recorded toolchain's command lines (PG_EXPORT_CXX applied): source compiled into object, the
        // headers it read written to depfile (-MMD); then the objects linked with the libraries into output
        std::vector<std::string> compileCommand(const std::filesystem::path& source, const std::filesystem::path& object,
                                                const std::filesystem::path& depfile);
        std::vector<std::string> linkCommand(const std::vector<std::filesystem::path>& objects, const std::string& output);

        // The headers a depfile (a make rule, as -MMD writes it) lists: its prerequisites after the first, the source
        std::vector<std::filesystem::path> depfileHeaders(const std::string& text);

        // "" when exe was linked after every lib and every one of headers is older than the newest lib;
        // otherwise the line telling to rebuild PgCompilerBootstrap. A lib missing is stale
        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::vector<std::filesystem::path>& headers);

        // The same for this executable and its recorded libraries (pg_export_toolchain.h)
        std::string staleReason(const std::vector<std::filesystem::path>& headers = {});

        // Writes request.output from request.dir. 0: written, the temp dir removed (kept with keepDir, its path
        // printed), "Exported <output>" printed. 1: what failed printed (the compiler's own output included), the
        // temp dir kept and its path printed
        int exportProgram(const Request& request);
    }
}
