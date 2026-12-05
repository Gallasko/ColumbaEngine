#ifndef APPLICATION_H
#define APPLICATION_H

#include "ECS/entitysystem.h"
#include "Helpers/scripthost.h"

class CompilerApp
{
public:
    CompilerApp(const std::string& fileName, bool enableProfiling = false, int argc = 0, char** argv = nullptr);
    ~CompilerApp();

    void setLoggerSink();

    int exec();

    void runREPL();
    void runFile(bool needCompile = true);

private:
    // True, after printing why, when the --export arguments can't be an export
    bool exportRefused(bool fromSource);

    pg::host::Options hostOptions() const;

    std::string fileName;
    bool profilingEnabled;
    bool needCompileOnly = false;
    bool needGeneratedBytecodeOutput = false;
    bool needSsaDump = false;       // --dump-ssa: the effects analysis's SSA of each function, before the run
    bool needDecodedDump = false;   // --dump-decoded: every function's decoded instructions (fused, paired) when first decoded
    bool needBytecodeDump = false;  // --dump-bytecode: every function's final bytecode, once its passes ran
    std::string outputFile;  // -o: where the compiled program is written (-c alone: temp.pgc)
    std::string typedNativesFile;  // --typed-natives: where each native fun's typed AST is written (.sz), the compile only
    std::string exportFile;  // --export: where the standalone executable is written (PgCompilerBootstrap only)
    bool exportWithoutFile = false;  // --export last on the line: refused, not taken as absent
    std::string tempDir;  // --temp: the export's intermediate files go there and are kept
    bool tempWithoutDir = false;  // --temp last on the line: refused
    bool needVerbose = false;  // --verbose: each step of the export, its time and its command
    pg::VmOptimizationLevel optimizationLevel = pg::VmOptimizationLevel::O3;
    int m_exitCode = 0;  // 1 only for an --export that wrote nothing: a plain run exits 0
    int m_argc;
    char** m_argv;
};

#endif