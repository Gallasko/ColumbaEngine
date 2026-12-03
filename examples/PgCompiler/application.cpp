#include "stdafx.h"

#include "application.h"

#include "logger.h"

#include "ECS/entitysystem.h"

#include "ECS/loggersystem.h"

#include "Compiler/chunk.h"
#include "Compiler/compiler_debug.h"

#include "Compiler/vm.h"
#include "Compiler/compiler.h"
#include "Helpers/osmodule.h"
#include "Compiler/aot/typed_sz.h"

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

                    print("method " + c->name.text + "." + methods.front()->name.text, ast::analysis::buildMethod(*methods.front(), locs, isNative, natives, nullptr));
                }
            }
        }
    }
}

Value nativeLogInfo(VM* vm, int argCount, Value* args)
{
    if (argCount != 1) {
        throw std::runtime_error("logInfo expects exactly one argument");
    }

    if (IS_STRING(args[0]))
    {
        LOG_INFO("DOM", vm->asString(args[0]));
    }
    else if (IS_INT(args[0]))
    {
        LOG_INFO("DOM", AS_INT(args[0]));
    }
    else if (IS_BOOL(args[0]))
    {
        LOG_INFO("DOM", AS_BOOL(args[0]));
    }
    else if (IS_DOUBLE(args[0]))
    {
        LOG_INFO("DOM", AS_DOUBLE(args[0]));
    }
    else
    {
        LOG_INFO("DOM", "Unsupported type for logInfo");
    }

    return makeBoolValue(true);
}

CompilerApp::CompilerApp(const std::string &fileName, bool enableProfiling, int argc, char** argv)
    : fileName(fileName), profilingEnabled(enableProfiling), m_argc(argc), m_argv(argv)
{
    LOG_THIS_MEMBER(DOM);
}

void CompilerApp::setLoggerSink()
{
    LOG_THIS_MEMBER(DOM);

    auto terminalSink = std::shared_ptr<pg::Logger::LogSink>(pg::Logger::registerSink<pg::TerminalSink>());

    auto* sink = dynamic_cast<pg::TerminalSink*>(terminalSink.get());
    if (sink)
    {
        sink->setVerboseInfo(false);  // Disable verbose info (domain, file, function)
    }

    terminalSink->addFilter("log", new pg::Logger::LogSink::FilterLogLevel(pg::Logger::InfoLevel::log));
    terminalSink->addFilter("mile", new pg::Logger::LogSink::FilterLogLevel(pg::Logger::InfoLevel::mile));
    terminalSink->addFilter("test", new pg::Logger::LogSink::FilterLogLevel(pg::Logger::InfoLevel::test));
    terminalSink->addFilter("warn", new pg::Logger::LogSink::FilterLogLevel(pg::Logger::InfoLevel::warning));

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

    if (not needInfo)
        terminalSink->addFilter("info", new pg::Logger::LogSink::FilterLogLevel(pg::Logger::InfoLevel::info));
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

    return 0;
}

void CompilerApp::runREPL()
{
    LOG_THIS_MEMBER(DOM);

    std::string input;
    std::string line;
    int braceDepth = 0;

    EntitySystem ecs;
    // ecs.setVMOptimizationLevel(VmOptimizationLevel::O0);

    setLoggerSink();

    std::unique_ptr<VM> vm(new VM());

    if (profilingEnabled)
    {
        vm->enableProfiling();
    }

    ecs.setupVm(*vm);
    // Commands, the environment and folders: for tools run from the command line, never for games
    vm->addNativeModule("os", OsModule{});
    // vm->addOptimizationPass(std::make_unique<ConstantUniformityPass>());
    // vm->addOptimizationPass(std::make_unique<LongJumpOptimizationPass>());
    // vm->addOptimizationPass(std::make_unique<RemoveDefGetGlobalRedunduncy>());

    // vm->enableBytecodeOptimization();
    // vm->enableOptimizationDebugging();

    // vm->addNativeModule("math", MathModule());

    // Register command-line argument access functions
    vm->defineNative("getArg", [this](VM* vm, int argCount, Value* args) -> Value {
        if (argCount != 1)
        {
            throw std::runtime_error("getArg expects exactly 1 argument (index)");
        }

        if (not IS_INT(args[0]))
        {
            throw std::runtime_error("getArg expects an integer argument");
        }

        int64_t index = AS_INT(args[0]);

        if (index < 0 or index >= m_argc)
        {
            return vm->createString("");
        }

        return vm->createString(m_argv[index]);
    });

    vm->defineNative("getArgCount", [this](VM*, int argCount, Value*) -> Value {
        if (argCount != 0)
        {
            throw std::runtime_error("getArgCount expects no arguments");
        }

        return makeIntValue(m_argc);
    });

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

void CompilerApp::runFile(bool needCompile)
{
    LOG_THIS_MEMBER(DOM);

    setLoggerSink();

    EntitySystem ecs;

    ecs.setVMOptimizationLevel(optimizationLevel);

    std::unique_ptr<VM> vm(new VM());

    if (profilingEnabled)
    {
        vm->enableProfiling();
    }

    ecs.setupVm(*vm);
    // Commands, the environment and folders: for tools run from the command line, never for games
    vm->addNativeModule("os", OsModule{});

    vm->defineNative("log", nativeLogInfo);

    // Register command-line argument access functions
    vm->defineNative("getArg", [this](VM* vmArg, int argCount, Value* args) -> Value {
        if (argCount != 1)
        {
            throw std::runtime_error("getArg expects exactly 1 argument (index)");
        }

        if (not IS_INT(args[0]))
        {
            throw std::runtime_error("getArg expects an integer argument");
        }

        int64_t index = AS_INT(args[0]);

        if (index < 0 or index >= m_argc)
        {
            return vmArg->createString("");
        }

        return vmArg->createString(m_argv[index]);
    });

    vm->defineNative("getArgCount", [this](VM*, int argCount, Value*) -> Value {
        if (argCount != 0)
        {
            throw std::runtime_error("getArgCount expects no arguments");
        }

        return makeIntValue(m_argc);
    });

    InterpretResult result;

    if (needCompile)
    {
        // vm->addOptimizationPass(std::make_uniqueh

        if (optimizationLevel != VmOptimizationLevel::O0)
        {
            vm->enableBytecodeOptimization();

            if (needGeneratedBytecodeOutput)
                vm->enableOptimizationDebugging();
        }

        // vm->disableBytecodeOptimization();

        std::cout << sizeof(Value) << " bytes per Value on this platform." << std::endl;

        // Register individual native functions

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

        if (optimizationLevel != VmOptimizationLevel::O0)
        {
            vm->listOptimizationPasses();
        }

        vm->currentFileName = fileName;

        if (needSsaDump)
            dumpSsa(vm.get(), fileName);

        // Written only when asked: a plain run leaves no file behind
        // --typed-natives alone writes no program: only its natives' typed AST
        const std::string compiledFile = not outputFile.empty() ? outputFile : needCompileOnly and typedNativesFile.empty() ? "temp.pgc" : "";

        result = vm->interpret(tokens, needCompileOnly, compiledFile);

        // A compile that failed leaves no file behind: a stale one would build the last good natives
        if (not typedNativesFile.empty() and result == InterpretResult::COMPILE_ERROR)
            std::remove(typedNativesFile.c_str());

        if (not typedNativesFile.empty() and result != InterpretResult::COMPILE_ERROR)
        {
            std::ofstream out(typedNativesFile, std::ios::binary | std::ios::trunc);
            out << pg::aot::typedNativesFile(vm->typedNatives);

            if (not out)
                LOG_ERROR(DOM, "Failed to write the typed natives to '" << typedNativesFile << "'");
        }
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

    switch (result)
    {
        case InterpretResult::OK:
            LOG_INFO(DOM, "File executed successfully");

            // LOG_INFO(DOM, "Results: " << vm->testOutput);
            std::cout << vm->testOutput << std::endl;

            break;
        case InterpretResult::COMPILE_ERROR:
            LOG_ERROR(DOM, "Compile error occurred");
            break;
        case InterpretResult::RUNTIME_ERROR:
            // What ran before the error still printed
            std::cout << vm->testOutput << std::endl;
            LOG_ERROR(DOM, "Runtime error occurred");
            break;
    }
}