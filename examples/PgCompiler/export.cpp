#include "export.h"

#include "pg_export_toolchain.h"

#include "Compiler/aot/cxx_literal.h"
#include "Helpers/process.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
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
            // Every file an export writes in its directory, and the one that marks a --temp directory as an export's
            const char* const exportFiles[] = {"program.pgc", "natives.sz", "natives.cpp", "natives.o", "natives.d",
                                               "payload.cpp", "payload.o", "payload.d", "program", "program.exe", nullptr};
            const char* const marker = ".pg_export";

            void step(const Request& request, const std::string& what, const std::vector<std::string>& command = {})
            {
                if (request.steps)
                    request.steps->done(what, command);
            }

            // A C++ string literal of text, escaped as the typed AST's strings are
            std::string cppLiteral(const std::string& text)
            {
                return "\"" + aot::cxxLiteralBody(text) + "\"";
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

        std::string tempDirRefusal(const std::filesystem::path& dir)
        {
            return reusableDirRefusal(dir, marker, "--temp");
        }

        void prepareTempDir(const std::filesystem::path& dir)
        {
            std::vector<std::string> files;
            appendAll(files, exportFiles);

            prepareReusableDir(dir, files, marker, "PgCompilerBootstrap --export --temp: its files are rewritten by each export");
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

            // Only the natives whose C++ was generated: the others run as bytecode and need nothing here. With
            // none, no array (a zero-length one is not C++): a null list of 0
            std::vector<const NativeOutcome*> compiled;

            for (const auto& outcome : outcomes)
                if (outcome.compiled())
                    compiled.push_back(&outcome);

            if (not compiled.empty())
            {
                out << "    const pg::host::ExportedNative natives[] = {\n";

                for (const NativeOutcome* outcome : compiled)
                    out << "        {" << cppLiteral(outcome->name) << ", " << cppLiteral(outcome->hash) << "},\n";

                out << "    };\n";
            }

            out << "}\n\n";

            out << "int main(int argc, char** argv)\n{\n";
            out << "    const pg::host::ExportedProgram program = {bytecode, " << bytecode.size() << ", " << cppLiteral(script) << ", "
                << static_cast<int>(level) << ", " << (compiled.empty() ? "nullptr" : "natives") << ", " << compiled.size() << "};\n\n";
            out << "    return pg::host::runExported(argc, argv, program);\n}\n";

            return out.str();
        }

        std::vector<std::string> compileCommand(const std::filesystem::path& source, const std::filesystem::path& object,
                                                const std::filesystem::path& depfile)
        {
            const char* cxx = std::getenv("PG_EXPORT_CXX");

            std::vector<std::string> command = {cxx and *cxx ? cxx : toolchain::compiler};

            appendAll(command, toolchain::compileFlags);

            command.insert(command.end(), {"-c", source.string(), "-MMD", "-MF", depfile.string(), "-o", object.string()});

            return command;
        }

        std::vector<std::string> linkCommand(const std::vector<std::filesystem::path>& objects, const std::string& output)
        {
            const char* cxx = std::getenv("PG_EXPORT_CXX");

            std::vector<std::string> command = {cxx and *cxx ? cxx : toolchain::compiler};

            for (const auto& object : objects)
                command.push_back(object.string());

            appendAll(command, toolchain::linkInputs);
            appendAll(command, toolchain::linkFlags);

            command.push_back("-o");
            command.push_back(output);

            return command;
        }

        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::vector<std::filesystem::path>& headers)
        {
            return staleReason(exe, libs, headers, "the engine changed since PgCompilerBootstrap was built: run make PgCompilerBootstrap");
        }

        std::string staleReason(const std::vector<std::filesystem::path>& headers)
        {
            std::vector<std::filesystem::path> libs;

            for (const char* const* lib = toolchain::linkInputs; *lib; ++lib)
                libs.push_back(*lib);

            std::error_code self;
            return staleReason(runningExecutable(self), libs, headers);
        }

        namespace
        {
            // Each step of exportProgram: "" when it did its part, otherwise what failed, the child's own
            // output printed before

            // program.pgc's bytes. A compile that wrote nothing compiled no statement: the program is empty,
            // and runs as such
            std::string readProgram(const Request& request, std::vector<char>& bytecode)
            {
                if (not std::filesystem::exists(request.dir / "program.pgc"))
                    return "";

                std::ifstream in(request.dir / "program.pgc", std::ios::binary);

                if (not in)
                    return "could not read " + (request.dir / "program.pgc").string();

                bytecode.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                return "";
            }

            // payload.cpp, the first of the sources
            std::string writePayload(const Request& request, const std::vector<char>& bytecode, std::vector<std::filesystem::path>& sources)
            {
                const auto payload = request.dir / "payload.cpp";

                {
                    std::ofstream out(payload, std::ios::trunc);
                    out << payloadSource(bytecode, request.script, request.level, request.outcomes);

                    if (not out)
                        return "could not write " + payload.string();
                }

                step(request, "wrote " + payload.string() + ", embedding the " + std::to_string(bytecode.size()) + " bytes of program.pgc");

                sources.push_back(payload);
                return "";
            }

            // natives.cpp from natives.sz, a source when a native got C++: this executable runs the generator,
            // as it is a PgCompilerBootstrap
            std::string generateNatives(const Request& request, std::vector<std::filesystem::path>& sources)
            {
                const bool hasCompiledNatives = std::any_of(request.outcomes.begin(), request.outcomes.end(),
                    [](const NativeOutcome& outcome) { return outcome.compiled(); });

                if (not hasCompiledNatives)
                    return "";

                std::error_code self;
                const auto exe = runningExecutable(self);

                if (self)
                    return "could not find the running executable: " + self.message();

                const auto natives = request.dir / "natives.cpp";
                const std::vector<std::string> generator = {exe.string(), toolchain::genNatives, (request.dir / "natives.sz").string(),
                                                            natives.string(), "export"};
                const auto generated = process::run(generator, {});

                if (generated.code != 0 or not std::filesystem::exists(natives))
                {
                    printOutput(generated.out);
                    printOutput(generated.err);
                    return "the natives generator exited with " + std::to_string(generated.code);
                }

                step(request, "generated the natives' C++ into " + natives.string(), generator);

                sources.push_back(natives);
                return "";
            }

            // Each source into its object, and the headers each compile read (its depfile)
            std::string compileSources(const Request& request, const std::vector<std::filesystem::path>& sources,
                                       std::vector<std::filesystem::path>& objects, std::vector<std::filesystem::path>& headers)
            {
                for (const auto& source : sources)
                {
                    auto object = source;
                    auto depfile = source;
                    object.replace_extension(".o");
                    depfile.replace_extension(".d");

                    const auto command = compileCommand(source, object, depfile);
                    const auto compiled = process::run(command, {});

                    if (compiled.code != 0)
                    {
                        printOutput(compiled.out);
                        printOutput(compiled.err);
                        return "the compiler exited with " + std::to_string(compiled.code);
                    }

                    step(request, "compiled " + source.filename().string() + " into " + object.string(), command);

                    objects.push_back(object);

                    std::ifstream in(depfile);
                    const std::string rule((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

                    for (auto& header : depfileHeaders(rule))
                        headers.push_back(std::move(header));
                }

                return "";
            }

            // Linked inside the directory, then copied: a failed link leaves an earlier <out> as it was
            std::string linkProgram(const Request& request, const std::vector<std::filesystem::path>& objects, const std::filesystem::path& linked)
            {
                const auto command = linkCommand(objects, linked.string());
                const auto build = process::run(command, {});

                if (build.code != 0)
                {
                    printOutput(build.out);
                    printOutput(build.err);
                    return "the linker exited with " + std::to_string(build.code);
                }

                step(request, "linked " + linked.string(), command);
                return "";
            }

            // Next to <out>, then renamed over it: <out> is the old program or the new one, never half of one,
            // and a running old program is replaced, not written into
            std::string install(const Request& request, const std::filesystem::path& linked)
            {
                if (const auto failure = installFile(linked, request.output); not failure.empty())
                    return failure;

                step(request, "copied it to " + request.output);
                return "";
            }

            // The temp dir removed (kept with keepDir, its path printed), then what stays interpreted
            void report(const Request& request)
            {
                std::error_code ignored;

                if (not request.keepDir)
                    std::filesystem::remove_all(request.dir, ignored);

                std::cout << "Exported " << request.output << std::endl;

                if (request.keepDir)
                    std::cout << "The intermediate files are in " << request.dir.string() << std::endl;

                // Last, where they are seen: each is a native running as bytecode
                for (const auto& outcome : request.outcomes)
                    if (not outcome.compiled())
                        std::cout << "native fun '" << outcome.name << "' stays interpreted ("
                                  << (outcome.file.empty() ? request.script : outcome.file) << ":" << outcome.line << ": " << outcome.reason << ")"
                                  << std::endl;

                // A module read from its .pgc brought no typed AST: none of its natives is in the list above
                std::set<std::string> named;

                for (const auto& [name, file] : request.modulesFromBytecode)
                    if (named.insert(file).second)
                        std::cout << "module '" << name << "' was loaded from " << file
                                  << ": its native funs stay interpreted (delete the .pgc to compile them)" << std::endl;
            }
        }

        int exportProgram(const Request& request)
        {
            std::vector<char> bytecode;
            std::vector<std::filesystem::path> sources;

            if (const auto failure = readProgram(request, bytecode); not failure.empty())
                return failed(request.dir, failure);

            if (const auto failure = writePayload(request, bytecode, sources); not failure.empty())
                return failed(request.dir, failure);

            if (const auto failure = generateNatives(request, sources); not failure.empty())
                return failed(request.dir, failure);

            std::vector<std::filesystem::path> objects;
            std::vector<std::filesystem::path> headers;

            if (const auto failure = compileSources(request, sources, objects, headers); not failure.empty())
                return failed(request.dir, failure);

            // What the compile read must be what the libraries were built from: a refusal, nothing to look into
            if (const auto stale = staleReason(headers); not stale.empty())
            {
                std::error_code ignored;

                if (not request.keepDir)
                    std::filesystem::remove_all(request.dir, ignored);

                std::cout << stale << std::endl;
                return 1;
            }

            step(request, "the engine libraries are newer than the " + std::to_string(headers.size()) + " headers the compile read");

#ifdef _WIN32
            const auto linked = request.dir / "program.exe";   // the linker adds .exe to a name without it
#else
            const auto linked = request.dir / "program";
#endif

            if (const auto failure = linkProgram(request, objects, linked); not failure.empty())
                return failed(request.dir, failure);

            if (const auto failure = install(request, linked); not failure.empty())
                return failed(request.dir, failure);

            report(request);
            return 0;
        }
    }
}
