#include "stdafx.h"

#include "application.h"

#include "logger.h"

#include "ECS/entitysystem.h"

#include "ECS/loggersystem.h"

#include "Compiler/chunk.h"
#include "Compiler/compiler_debug.h"

#include "Compiler/vm.h"
#include "Compiler/compiler.h"
#include "Helpers/scripthost.h"
#include "Compiler/aot/typed_sz.h"

#ifdef PG_MINIMAL_BUILD
#include "export.h"
#endif

#include <filesystem>
#include <fstream>

#include "constant_uniformity_pass.h"
#include "Interpreter/lexer.h"

#include "Compiler/pass/long_jump_optimization_pass.h"
#include "Compiler/pass/basic_operator_local_indexing.h"

#include "Compiler/pass/remove_def_get_global_redunduncy.h"

#include "Compiler/pass/constant_var_access.h"
#include "Compiler/pass/fuse_op_pop.h"
#include "Compiler/pass/constant_folding.h"
#include "Compiler/pass/increment_optimization_pass.h"
#include "Compiler/pass/simplify_constant_pass.h"

#include "Helpers/mathmodule.h"
#include "Helpers/randommodule.h"
#include "Helpers/stringmodule.h"

#include "Compiler/ast/analysis/ssa.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/program_view.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"

#include <set>

using namespace pg;

namespace {
    static const char *const DOM = "App";

    // What --typed-natives writes, and what an export hands gen_natives.pg
    void writeTypedNatives(const VM& vm, const std::string& path)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << pg::aot::typedNativesFile(vm.typedNatives);

        if (not out)
            LOG_ERROR(DOM, "Failed to write the typed natives to '" << path << "'");
    }

    // --dump-ssa: the SSA the effects analysis builds for each function and method of the file, as
    // parsed (/src/Engine/Compiler/ast/analysis/ssa.h), each value with the type the inference pass
    // gives it (/src/Engine/Compiler/ast/analysis/typer.h; a parameter without a specifier is unknown).
    // Imported files are not shown
    void dumpSsa(VM* vm, const std::string& fileName)
    {
        Lexer lexer;
        lexer.readFromFile(fileName);

        Parser parser(lexer.getTokens());
        auto statements = parser.parse();

        if (parser.hasError())
            return;

        std::set<std::string> defined;

        for (auto scan = statements; not scan.empty(); scan.pop())
            if (scan.front() and scan.front()->kind() == AstKind::FunctionStatement)
                defined.insert(std::static_pointer_cast<FunctionStatement>(scan.front())->name.text);

        auto isNative = [&defined](const std::string& name) { return defined.count(name) == 0; };
        const ast::analysis::NativeFacts natives(vm);

        ast::analysis::ProgramTypes types(vm, ast::readProgram(vm, statements), &statements);

        // A value's type, joined over every specialization of its function typed so far
        auto typeOf = [&types](const void* origin) -> std::string {
            ast::analysis::Type joined;
            bool found = false;

            for (const auto* f : types.all())
            {
                const auto it = f->expressions.find(static_cast<const Expression*>(origin));

                if (it != f->expressions.end())
                {
                    joined = found ? joined.join(it->second) : it->second;
                    found = true;
                }
            }

            return found ? joined.text() : "";
        };

        auto print = [&typeOf](const std::string& title, const ast::analysis::BodyIR& ir) {
            std::cout << "== " << title << " ==" << std::endl << ir.dump(typeOf) << std::endl;
        };

        for (auto scan = statements; not scan.empty(); scan.pop())
            if (scan.front() and scan.front()->kind() == AstKind::FunctionStatement)
                types.typeOf(*std::static_pointer_cast<FunctionStatement>(scan.front()), {});

        for (auto scan = statements; not scan.empty(); scan.pop())
        {
            const auto& s = scan.front();

            if (not s)
                continue;

            if (s->kind() == AstKind::FunctionStatement)
            {
                auto f = std::static_pointer_cast<FunctionStatement>(s);
                ast::analysis::Locations locs;

                print((f->isNative ? "native fun " : "fun ") + f->name.text, ast::analysis::buildFunction(*f, locs, isNative, natives));
            }
            else if (s->kind() == AstKind::ClassStatement)
            {
                auto c = std::static_pointer_cast<ClassStatement>(s);

                for (auto methods = c->methods; not methods.empty(); methods.pop())
                {
                    ast::analysis::Locations locs;

                    print("method " + c->name.text + "." + methods.front()->name.text,
                          ast::analysis::buildMethod(*methods.front(), locs, isNative, natives, nullptr));
                }
            }
        }
    }
}

CompilerApp::CompilerApp(const std::string &fileName, bool enableProfiling, int argc, char** argv)
    : fileName(fileName), profilingEnabled(enableProfiling), m_argc(argc), m_argv(argv)
{
    LOG_THIS_MEMBER(DOM);
}

host::Options CompilerApp::hostOptions() const
{
    host::Options options;
    options.level = optimizationLevel;
    options.profiling = profilingEnabled;

    // getArg reads the raw argv, flags included
    for (int i = 0; i < m_argc; i++)
        options.args.push_back(m_argv[i]);

    return options;
}

void CompilerApp::setLoggerSink()
{
    LOG_THIS_MEMBER(DOM);

    bool needInfo = false;
    for (int i = 1; i < m_argc; i++)
    {
        std::string arg = m_argv[i];

        if (arg == "--info" or arg == "-i")
        {
            needInfo = true;
        }
        else if (arg == "--generated-bytecode" or arg == "-gb")
        {
            needGeneratedBytecodeOutput = true;
        }
        else if (arg == "--compile-only" or arg == "-c")
        {
            needCompileOnly = true;
        }
        else if (arg == "--dump-ssa")
        {
            needSsaDump = true;
        }
        else if (arg == "--dump-decoded")
        {
            needDecodedDump = true;
        }
        else if (arg == "--dump-bytecode")
        {
            needBytecodeDump = true;
        }
        else if ((arg == "--output" or arg == "-o") and i + 1 < m_argc)
        {
            outputFile = m_argv[++i];
        }
        else if (arg == "--typed-natives" and i + 1 < m_argc)
        {
            typedNativesFile = m_argv[++i];
            needCompileOnly = true;
        }
        else if (arg == "--export")
        {
            if (i + 1 < m_argc)
                exportFile = m_argv[++i];
            else
                exportWithoutFile = true;
        }
        else if (arg == "--temp")
        {
            if (i + 1 < m_argc)
                tempDir = m_argv[++i];
            else
                tempWithoutDir = true;
        }
        else if (arg == "--verbose")
        {
            needVerbose = true;
        }
        else if (arg == "-O0")
        {
            optimizationLevel = VmOptimizationLevel::O0;
        }
        else if (arg == "-O1")
        {
            optimizationLevel = VmOptimizationLevel::O1;
        }
        else if (arg == "-O2")
        {
            optimizationLevel = VmOptimizationLevel::O2;
        }
        else if (arg == "-O3")
        {
            optimizationLevel = VmOptimizationLevel::O3;
        }
    }

    host::setLogSink(needInfo);
}

CompilerApp::~CompilerApp()
{
    LOG_THIS_MEMBER(DOM);
}

int CompilerApp::exec()
{
    LOG_THIS_MEMBER(DOM);

    if (not fileName.empty())
    {
        if (fileName.find(".pgc") != std::string::npos)
            runFile(false);
        else
            runFile();
    }
    else
        runREPL();

    return m_exitCode;
}

void CompilerApp::runREPL()
{
    LOG_THIS_MEMBER(DOM);

    std::string input;
    std::string line;
    int braceDepth = 0;

    EntitySystem ecs;

    setLoggerSink();

    if (exportRefused(false))
        return;

    std::unique_ptr<VM> vm(new VM());

    host::setupVm(ecs, *vm, hostOptions());

    std::cout << "PgCompiler REPL - Enter 'exit' to quit\n";
    std::cout << "> ";

    while (std::getline(std::cin, line))
    {
        if (line == "exit" && input.empty())
        {
            break;
        }

        if (not input.empty())
        {
            input += "\n";
        }

        input += line;

        // Count braces to determine if we're in a block
        for (char c : line)
        {
            if (c == '{')
            {
                braceDepth++;
            }
            else if (c == '}')
            {
                braceDepth--;
            }
        }

        // Execute only when all blocks are closed and we have input
        if (braceDepth == 0 && not input.empty())
        {
            std::cout << "[=] Executing...\n";
            vm->interpretFromText(input);

            input.clear();
            std::cout << "> ";
        }
        else if (braceDepth > 0)
        {
            // Show continuation prompt based on nesting depth
            std::cout << ">";
            for (int i = 0; i < braceDepth; i++)
            {
                std::cout << ">";
            }
            std::cout << " ";
        }
        else
        {
            std::cout << "> ";
        }
    }

    std::cout << "Goodbye!\n";
}

bool CompilerApp::exportRefused([[maybe_unused]] bool fromSource)
{
    if (exportFile.empty() and not exportWithoutFile)
    {
        if (tempDir.empty() and not tempWithoutDir and not needVerbose)
            return false;

        // Alone they would do nothing: a run with no trace of the flags given
        m_exitCode = 1;
        std::cout << "--temp and --verbose go with --export: PgCompilerBootstrap --export <file> --temp <dir> --verbose script.pg" << std::endl;
        return true;
    }

    m_exitCode = 1;

#ifndef PG_MINIMAL_BUILD
    // This VM has the full engine's modules (random, ui...): a script could compile here and fail in the executable
    std::cout << "--export is PgCompilerBootstrap's: its VM is the one an exported program has" << std::endl;
    return true;
#else
    std::error_code ignored;

    if (exportWithoutFile)
        std::cout << "--export needs an output file: PgCompilerBootstrap --export <file> script.pg" << std::endl;
    else if (fileName.empty())
        std::cout << "--export needs a script: PgCompilerBootstrap --export <file> script.pg" << std::endl;
    else if (not fromSource)
        std::cout << "--export takes a .pg script, not the compiled " << fileName << std::endl;
    else if (needCompileOnly and typedNativesFile.empty())
        std::cout << "--export writes an executable: it can't be combined with --compile-only (-c)" << std::endl;
    else if (not outputFile.empty())
        std::cout << "--export writes an executable: it can't be combined with --output (-o)" << std::endl;
    else if (not typedNativesFile.empty())
        std::cout << "--export writes an executable: it can't be combined with --typed-natives" << std::endl;
    else if (not std::filesystem::is_regular_file(fileName, ignored) or not std::ifstream(fileName))
        std::cout << "cannot read " << fileName << std::endl;
    else if (std::filesystem::exists(exportFile, ignored) and std::filesystem::equivalent(exportFile, fileName, ignored))
        std::cout << "--export " << exportFile << " is the script: it would be overwritten" << std::endl;
    else if (auto parent = std::filesystem::path(exportFile).parent_path(); not parent.empty() and not std::filesystem::is_directory(parent, ignored))
        std::cout << "--export " << exportFile << ": the directory " << parent.string() << " does not exist" << std::endl;
    else if (tempWithoutDir)
        std::cout << "--temp needs a directory: PgCompilerBootstrap --export <file> --temp <dir> script.pg" << std::endl;
    else if (auto reason = tempDir.empty() ? std::string() : exporter::tempDirRefusal(tempDir); not reason.empty())
        std::cout << reason << std::endl;
    else
    {
        // Last: the libraries must be the ones this executable was linked with (the headers the payload
        // reads are checked once it is compiled)
        const auto stale = exporter::staleReason();

        if (stale.empty())
            return false;

        std::cout << stale << std::endl;
    }

    return true;
#endif
}

void CompilerApp::runFile(bool needCompile)
{
    LOG_THIS_MEMBER(DOM);

    setLoggerSink();

    if (exportRefused(needCompile))
        return;

    EntitySystem ecs;

    std::unique_ptr<VM> vm(new VM());

    host::setupVm(ecs, *vm, hostOptions());

    InterpretResult result;

    if (needCompile)
    {
        if (optimizationLevel != VmOptimizationLevel::O0)
        {
            vm->enableBytecodeOptimization();

            if (needGeneratedBytecodeOutput)
                vm->enableOptimizationDebugging();
        }

        std::cout << sizeof(Value) << " bytes per Value on this platform." << std::endl;

        // Register individual native functions

#ifdef PG_MINIMAL_BUILD
        // --verbose: reading the script is the export's first step
        exporter::Steps steps(needVerbose);
#endif

        Lexer lexer;

        try
        {
            lexer.readFromFile(fileName);
        }
        catch(const std::exception& e)
        {
            LOG_ERROR(DOM, "Failed to read file '" << fileName << "': " << e.what());
            return;
        }

        auto tokens = lexer.getTokens();

        vm->printFinalBytecode = needBytecodeDump;

        if (needDecodedDump)
            setDecodedDumpStream(&std::cout);

        if (optimizationLevel != VmOptimizationLevel::O0)
        {
            vm->listOptimizationPasses();
        }

        vm->currentFileName = fileName;

        if (needSsaDump)
            dumpSsa(vm.get(), fileName);

#ifdef PG_MINIMAL_BUILD
        if (not exportFile.empty())
        {
            m_exitCode = 1;

            // --temp: the user's directory, kept whatever happens
            const bool keepDir = not tempDir.empty();

            steps.done("read " + fileName + ", " + std::to_string(tokens.size()) + " tokens");

            std::filesystem::path dir;

            try
            {
                if (keepDir)
                {
                    dir = tempDir;
                    exporter::prepareTempDir(dir);
                }
                else
                    dir = exporter::makeTempDir();
            }
            catch (const std::exception& e)
            {
                std::cout << "Export failed: no temporary directory (" << e.what() << ")" << std::endl;
                return;
            }

            try
            {
                const auto program = dir / "program.pgc";

                result = vm->interpret(tokens, true, program.string());

                if (result == InterpretResult::COMPILE_ERROR)
                {
                    if (not keepDir)
                        std::filesystem::remove_all(dir);

                    host::report(*vm, result);
                    return;
                }

                std::error_code noFile;
                const auto size = std::filesystem::file_size(program, noFile);

                steps.done("compiled at O" + std::to_string(static_cast<int>(optimizationLevel)) + " into " + program.string() + ", "
                           + std::to_string(noFile ? 0 : size) + " bytes");

                writeTypedNatives(*vm, (dir / "natives.sz").string());

                // Which natives get C++ and which stay bytecode, by name
                std::string compiled, interpreted;

                for (const auto& outcome : vm->nativeOutcomes)
                {
                    auto& names = outcome.hash.empty() ? interpreted : compiled;
                    names += (names.empty() ? "" : ", ") + outcome.name;
                }

                steps.done("wrote the typed natives into " + (dir / "natives.sz").string() + ": " +
                    (vm->nativeOutcomes.empty() ? "no native fun" : "C++ for " + (compiled.empty() ? "none" : compiled) +
                    (interpreted.empty() ? "" : ", interpreted: " + interpreted)));

                m_exitCode = exporter::exportProgram({fileName, exportFile, optimizationLevel, dir, vm->nativeOutcomes,
                                                      vm->modulesFromBytecode, keepDir, &steps});
            }
            catch (const std::exception& e)
            {
                // Nothing leaves the temporary directory unnamed: a throw before the exporter took it over removes it
                std::error_code ignored;

                if (not keepDir)
                    std::filesystem::remove_all(dir, ignored);
                std::cout << "Export failed: " << e.what() << std::endl;
                m_exitCode = 1;
            }

            return;
        }
#endif

        // Written only when asked: a plain run leaves no file behind
        // --typed-natives alone writes no program: only its natives' typed AST
        const std::string compiledFile = not outputFile.empty() ? outputFile : needCompileOnly and typedNativesFile.empty() ? "temp.pgc" : "";

        result = vm->interpret(tokens, needCompileOnly, compiledFile);

        // A compile that failed leaves no file behind: a stale one would build the last good natives
        if (not typedNativesFile.empty() and result == InterpretResult::COMPILE_ERROR)
            std::remove(typedNativesFile.c_str());

        if (not typedNativesFile.empty() and result != InterpretResult::COMPILE_ERROR)
            writeTypedNatives(*vm, typedNativesFile);
    }
    else
    {
        result = vm->interpretFromBytecodeFile(fileName);
    }

    if (profilingEnabled)
    {
        vm->printProfilingReport();
        vm->printProfilingSourceReport();
        vm->printProfilingBytecodeReport();
        vm->printAllFunctionsBytecodeWithPerformance();
    }

    host::report(*vm, result);
}
