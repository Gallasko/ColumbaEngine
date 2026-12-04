#pragma once

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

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
        struct Request
        {
            std::string script;                  // as given: getArg(1) of the executable
            std::string output;
            VmOptimizationLevel level;
            std::filesystem::path dir;           // the temporary directory: program.pgc and natives.sz are in it
            std::vector<NativeOutcome> outcomes; // vm.nativeOutcomes
            std::vector<std::pair<std::string, std::string>> modulesFromBytecode; // vm.modulesFromBytecode
        };

        // A fresh temporary directory, temp_directory_path()/"pg_export_<pid>_<n>"
        std::filesystem::path makeTempDir();

        // payload.cpp's text: the bytes as an array, the script as an escaped C++ literal, the outcomes with a hash
        // as the natives list, and a main that returns pg::host::runExported(...)
        std::string payloadSource(const std::vector<char>& bytecode, const std::string& script,
                                  VmOptimizationLevel level, const std::vector<NativeOutcome>& outcomes);

        // The recorded toolchain's command line compiling and linking sources into output (PG_EXPORT_CXX applied)
        std::vector<std::string> compileCommand(const std::vector<std::filesystem::path>& sources, const std::string& output);

        // "" when exe was linked after every lib and every header (.h, .hpp, .inc) under headerDir is older
        // than the newest lib; otherwise the line telling to rebuild PgCompilerBootstrap. A lib missing is stale
        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::filesystem::path& headerDir);

        // This executable, its recorded libraries and the engine's headers (pg_export_toolchain.h)
        std::string staleReason();

        // Writes request.output from request.dir. 0: written, the temp dir removed, "Exported <output>" printed.
        // 1: what failed printed (the compiler's own output included), the temp dir kept and its path printed
        int exportProgram(const Request& request);
    }
}
