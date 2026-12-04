#include "export.h"

#include "pg_export_toolchain.h"

#include "Helpers/process.h"

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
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

            // A child's output as it came, ended by a newline: the lines after it start on their own
            void printOutput(const std::string& text)
            {
                std::cout << text;

                if (not text.empty() and text.back() != '\n')
                    std::cout << '\n';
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

        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::filesystem::path& headerDir)
        {
            const std::string stale = "the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap";

            std::error_code error;
            const auto built = std::filesystem::last_write_time(exe, error);

            if (error)
                return stale;

            auto newestLib = std::filesystem::file_time_type::min();

            for (const auto& lib : libs)
            {
                const auto time = std::filesystem::last_write_time(lib, error);

                if (error or time > built)
                    return stale;

                newestLib = std::max(newestLib, time);
            }

            // One walk: a header edited since the libraries were built would compile the payload against
            // another layout than the one it links with
            std::filesystem::recursive_directory_iterator it(headerDir, std::filesystem::directory_options::skip_permission_denied, error);

            for (; not error and it != std::filesystem::recursive_directory_iterator(); it.increment(error))
            {
                const auto extension = it->path().extension();

                if (extension != ".h" and extension != ".hpp" and extension != ".inc")
                    continue;

                std::error_code ignored;

                if (it->is_regular_file(ignored) and it->last_write_time(ignored) > newestLib)
                    return stale;
            }

            return "";
        }

        std::string staleReason()
        {
            std::vector<std::filesystem::path> libs;

            for (const char* const* lib = toolchain::linkInputs; *lib; ++lib)
                libs.push_back(*lib);

            return staleReason("/proc/self/exe", libs, toolchain::engineHeaders);
        }

        int exportProgram(const Request& request)
        {
            // A compile that wrote nothing compiled no statement: the program is empty, and runs as such
            std::vector<char> bytecode;

            if (std::filesystem::exists(request.dir / "program.pgc"))
            {
                std::ifstream in(request.dir / "program.pgc", std::ios::binary);

                if (not in)
                    return failed(request.dir, "could not read " + (request.dir / "program.pgc").string());

                bytecode.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }

            const auto payload = request.dir / "payload.cpp";

            {
                std::ofstream out(payload, std::ios::trunc);
                out << payloadSource(bytecode, request.script, request.level, request.outcomes);

                if (not out)
                    return failed(request.dir, "could not write " + payload.string());
            }

            std::vector<std::filesystem::path> sources = {payload};

            const bool hasCompiledNatives = std::any_of(request.outcomes.begin(), request.outcomes.end(),
                [](const NativeOutcome& outcome) { return not outcome.hash.empty(); });

            if (hasCompiledNatives)
            {
                // This executable runs the generator: it is a PgCompilerBootstrap
                std::error_code self;
                const auto exe = std::filesystem::read_symlink("/proc/self/exe", self);

                if (self)
                    return failed(request.dir, "could not find the running executable: " + self.message());

                const auto natives = request.dir / "natives.cpp";
                const auto generated = process::run({exe.string(), toolchain::genNatives, (request.dir / "natives.sz").string(), natives.string(), "export"}, {});

                if (generated.code != 0 or not std::filesystem::exists(natives))
                {
                    printOutput(generated.out);
                    printOutput(generated.err);
                    return failed(request.dir, "the natives generator exited with " + std::to_string(generated.code));
                }

                sources.push_back(natives);
            }

            // Linked inside the directory, then copied: a failed link leaves an earlier <out> as it was
            const auto linked = request.dir / "program";
            const auto build = process::run(compileCommand(sources, linked.string()), {});

            if (build.code != 0)
            {
                printOutput(build.out);
                printOutput(build.err);
                return failed(request.dir, "the compiler exited with " + std::to_string(build.code));
            }

            // Next to <out>, then renamed over it: <out> is the old program or the new one, never half of one,
            // and a running old program is replaced, not written into
            const std::string beside = request.output + ".pg_export_tmp";

            std::error_code error;
            std::filesystem::copy_file(linked, beside, std::filesystem::copy_options::overwrite_existing, error);

            if (not error)
                std::filesystem::rename(beside, request.output, error);

            if (error)
            {
                std::error_code ignored;
                std::filesystem::remove(beside, ignored);

                return failed(request.dir, "could not write " + request.output + ": " + error.message());
            }

            std::filesystem::remove_all(request.dir, error);

            std::cout << "Exported " << request.output << std::endl;

            // Last, where they are seen: each is a native running as bytecode
            for (const auto& outcome : request.outcomes)
                if (outcome.hash.empty())
                    std::cout << "native fun '" << outcome.name << "' stays interpreted (" << (outcome.file.empty() ? request.script : outcome.file)
                              << ":" << outcome.line << ": " << outcome.reason << ")" << std::endl;

            // A module read from its .pgc brought no typed AST: none of its natives is in the list above
            std::set<std::string> named;

            for (const auto& [name, file] : request.modulesFromBytecode)
                if (named.insert(file).second)
                    std::cout << "module '" << name << "' was loaded from " << file << ": its native funs stay interpreted (delete the .pgc to compile them)" << std::endl;

            return 0;
        }
    }
}
