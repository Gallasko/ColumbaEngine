#include "export.h"

#include "pg_export_toolchain.h"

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
                                               "payload.cpp", "payload.o", "payload.d", "program", nullptr};
            const char* const marker = ".pg_export";

            void step(const Request& request, const std::string& what, const std::vector<std::string>& command = {})
            {
                if (request.steps)
                    request.steps->done(what, command);
            }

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
                        const char digits[] = {'\\', static_cast<char>('0' + (byte >> 6)), static_cast<char>('0' + ((byte >> 3) & 7)),
                                               static_cast<char>('0' + (byte & 7))};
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

        void Steps::done(const std::string& what, const std::vector<std::string>& command)
        {
            const auto now = std::chrono::steady_clock::now();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
            last = now;

            if (not on)
                return;

            std::cout << "export: " << what << " (" << ms << " ms)" << std::endl;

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

        std::string tempDirRefusal(const std::filesystem::path& dir)
        {
            std::error_code error;

            if (not std::filesystem::exists(dir, error))
                return "";

            if (not std::filesystem::is_directory(dir, error))
                return "--temp " + dir.string() + " is not a directory";

            if (std::filesystem::exists(dir / marker, error))
                return "";

            const bool empty = std::filesystem::is_empty(dir, error);

            if (error)
                return "--temp " + dir.string() + ": " + error.message();

            if (not empty)
                return "--temp " + dir.string() + " has other files in it: give a new or empty directory (an export would overwrite them)";

            return "";
        }

        void prepareTempDir(const std::filesystem::path& dir)
        {
            std::filesystem::create_directories(dir);

            // An earlier export's files would pass for this one's: a program.pgc read as this program, a natives.cpp built
            for (const char* const* name = exportFiles; *name; ++name)
                std::filesystem::remove(dir / *name);

            std::ofstream out(dir / marker, std::ios::trunc);
            out << "PgCompilerBootstrap --export --temp: its files are rewritten by each export\n";

            if (not out)
                throw std::filesystem::filesystem_error("could not write", dir / marker, std::make_error_code(std::errc::io_error));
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

        std::vector<std::filesystem::path> depfileHeaders(const std::string& text)
        {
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

        std::string staleReason(const std::filesystem::path& exe, const std::vector<std::filesystem::path>& libs,
                                const std::vector<std::filesystem::path>& headers)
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

            // A header edited since the libraries were built: the payload would see another layout than the
            // one it links with
            for (const auto& header : headers)
            {
                const auto time = std::filesystem::last_write_time(header, error);

                if (not error and time > newestLib)
                    return stale;
            }

            return "";
        }

        std::string staleReason(const std::vector<std::filesystem::path>& headers)
        {
            std::vector<std::filesystem::path> libs;

            for (const char* const* lib = toolchain::linkInputs; *lib; ++lib)
                libs.push_back(*lib);

            return staleReason("/proc/self/exe", libs, headers);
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

            step(request, "wrote " + payload.string() + ", embedding the " + std::to_string(bytecode.size()) + " bytes of program.pgc");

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
                const std::vector<std::string> generator = {exe.string(), toolchain::genNatives, (request.dir / "natives.sz").string(),
                                                            natives.string(), "export"};
                const auto generated = process::run(generator, {});

                if (generated.code != 0 or not std::filesystem::exists(natives))
                {
                    printOutput(generated.out);
                    printOutput(generated.err);
                    return failed(request.dir, "the natives generator exited with " + std::to_string(generated.code));
                }

                step(request, "generated the natives' C++ into " + natives.string(), generator);

                sources.push_back(natives);
            }

            std::vector<std::filesystem::path> objects;
            std::vector<std::filesystem::path> headers;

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
                    return failed(request.dir, "the compiler exited with " + std::to_string(compiled.code));
                }

                step(request, "compiled " + source.filename().string() + " into " + object.string(), command);

                objects.push_back(object);

                std::ifstream in(depfile);
                const std::string rule((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

                for (auto& header : depfileHeaders(rule))
                    headers.push_back(std::move(header));
            }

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

            // Linked inside the directory, then copied: a failed link leaves an earlier <out> as it was
            const auto linked = request.dir / "program";
            const auto link = linkCommand(objects, linked.string());
            const auto build = process::run(link, {});

            if (build.code != 0)
            {
                printOutput(build.out);
                printOutput(build.err);
                return failed(request.dir, "the linker exited with " + std::to_string(build.code));
            }

            step(request, "linked " + linked.string(), link);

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

            step(request, "copied it to " + request.output);

            if (not request.keepDir)
                std::filesystem::remove_all(request.dir, error);

            std::cout << "Exported " << request.output << std::endl;

            if (request.keepDir)
                std::cout << "The intermediate files are in " << request.dir.string() << std::endl;

            // Last, where they are seen: each is a native running as bytecode
            for (const auto& outcome : request.outcomes)
                if (outcome.hash.empty())
                    std::cout << "native fun '" << outcome.name << "' stays interpreted (" << (outcome.file.empty() ? request.script : outcome.file)
                              << ":" << outcome.line << ": " << outcome.reason << ")" << std::endl;

            // A module read from its .pgc brought no typed AST: none of its natives is in the list above
            std::set<std::string> named;

            for (const auto& [name, file] : request.modulesFromBytecode)
                if (named.insert(file).second)
                    std::cout << "module '" << name << "' was loaded from " << file
                              << ": its native funs stay interpreted (delete the .pgc to compile them)" << std::endl;

            return 0;
        }
    }
}
