#include "export.h"

#include "pg_export_toolchain.h"

#include "Helpers/process.h"

#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace pg
{
    namespace exporter
    {
        namespace
        {
            // A C++ string literal of text: quotes and backslashes escaped, any other byte outside
            // printable ASCII as three octal digits (a fourth digit can't extend it)
            std::string cppLiteral(const std::string& text)
            {
                std::string literal = "\"";

                for (const char c : text)
                {
                    const auto byte = static_cast<unsigned char>(c);

                    if (c == '"' or c == '\\')
                    {
                        literal += '\\';
                        literal += c;
                    }
                    else if (byte < 0x20 or byte > 0x7e)
                    {
                        const char digits[] = {'\\', static_cast<char>('0' + (byte >> 6)), static_cast<char>('0' + ((byte >> 3) & 7)), static_cast<char>('0' + (byte & 7))};
                        literal.append(digits, 4);
                    }
                    else
                        literal += c;
                }

                return literal + "\"";
            }

            void appendAll(std::vector<std::string>& to, const char* const* list)
            {
                for (; *list; ++list)
                    to.push_back(*list);
            }

            // Kept for the user to look into: the reason, then where everything is
            int failed(const std::filesystem::path& dir, const std::string& what)
            {
                std::cout << "Export failed: " << what << std::endl;
                std::cout << "The intermediate files are kept in " << dir.string() << std::endl;

                return 1;
            }
        }

        std::filesystem::path makeTempDir()
        {
            static int n = 0;

            // create_directory is false when the path is there already: an old run's, never reused
            for (;;)
            {
                const auto dir = std::filesystem::temp_directory_path() / ("pg_export_" + std::to_string(getpid()) + "_" + std::to_string(n++));

                if (std::filesystem::create_directory(dir))
                    return dir;
            }
        }

        std::string payloadSource(const std::vector<char>& bytecode, const std::string& script,
                                  VmOptimizationLevel level, const std::vector<NativeOutcome>& outcomes)
        {
            std::ostringstream out;

            out << "// Written by PgCompilerBootstrap --export: the compiled program of " << cppLiteral(script) << "\n";
            out << "#include \"Helpers/scripthost.h\"\n\n";
            out << "namespace\n{\n";

            // One element at least: a zero-length array is not C++
            out << "    const unsigned char bytecode[] = {";

            for (size_t i = 0; i < bytecode.size(); ++i)
                out << (i % 24 == 0 ? "\n        " : "") << static_cast<unsigned>(static_cast<unsigned char>(bytecode[i])) << ",";

            if (bytecode.empty())
                out << "0";

            out << "\n    };\n\n";

            // Only the natives whose C++ was generated: the others run as bytecode and need nothing here
            out << "    const char* const natives[] = {\n";

            for (const auto& outcome : outcomes)
                if (not outcome.hash.empty())
                    out << "        " << cppLiteral(outcome.name) << ", " << cppLiteral(outcome.hash) << ",\n";

            out << "        nullptr\n    };\n}\n\n";

            out << "int main(int argc, char** argv)\n{\n";
            out << "    const pg::host::ExportedProgram program = {bytecode, " << bytecode.size() << ", " << cppLiteral(script) << ", "
                << static_cast<int>(level) << ", natives};\n\n";
            out << "    return pg::host::runExported(argc, argv, program);\n}\n";

            return out.str();
        }

        std::vector<std::string> compileCommand(const std::vector<std::filesystem::path>& sources, const std::string& output)
        {
            const char* cxx = std::getenv("PG_EXPORT_CXX");

            std::vector<std::string> command = {cxx and *cxx ? cxx : toolchain::compiler};

            appendAll(command, toolchain::compileFlags);

            for (const auto& source : sources)
                command.push_back(source.string());

            appendAll(command, toolchain::linkInputs);
            appendAll(command, toolchain::linkFlags);

            command.push_back("-o");
            command.push_back(output);

            return command;
        }

        int exportProgram(const Request& request)
        {
            std::ifstream in(request.dir / "program.pgc", std::ios::binary);

            if (not in)
                return failed(request.dir, "no compiled program in " + (request.dir / "program.pgc").string());

            const std::vector<char> bytecode((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

            const auto payload = request.dir / "payload.cpp";

            {
                std::ofstream out(payload, std::ios::trunc);
                out << payloadSource(bytecode, request.script, request.level, request.outcomes);

                if (not out)
                    return failed(request.dir, "could not write " + payload.string());
            }

            std::vector<std::filesystem::path> sources = {payload};

            if (std::filesystem::exists(request.dir / "natives.cpp"))
                sources.push_back(request.dir / "natives.cpp");

            // Linked inside the directory, then copied: a failed link leaves an earlier <out> as it was
            const auto linked = request.dir / "program";
            const auto build = process::run(compileCommand(sources, linked.string()), {});

            if (build.code != 0)
            {
                std::cout << build.out << build.err;
                return failed(request.dir, "the compiler exited with " + std::to_string(build.code));
            }

            std::error_code error;
            std::filesystem::copy_file(linked, request.output, std::filesystem::copy_options::overwrite_existing, error);

            if (error)
                return failed(request.dir, "could not write " + request.output + ": " + error.message());

            std::filesystem::remove_all(request.dir, error);

            std::cout << "Exported " << request.output << std::endl;

            return 0;
        }
    }
}
