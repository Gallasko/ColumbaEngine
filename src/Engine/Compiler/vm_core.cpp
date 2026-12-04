#include "stdafx.h"

#include "vm.h"

#include <iostream>

#include "compiler.h"

#include "ast/ast_compiler.h"
#include "ast/ast_pass.h"

#include "Interpreter/lexer.h"

#include "compiler_debug.h"

#include <chrono>
#include <unordered_set>

#include "pgconstant.h"

#include "chunk_serializer.h"

#include "decoded_chunk.h"

#include "Profiler/profiler.h"

namespace pg
{
    UniqueIdGenerator VM::globalIdGenerator;

    static void predecodeFunctionTree(ObjFunction* funcObj, VM* vm);

    bool isValueNumber(const Value& val)
    {
        if (IS_INT(val) or IS_DOUBLE(val))
            return true;

        return false;
    }

    bool isValueTrue(Value val)
    {
        if (IS_BOOL(val))
            return AS_BOOL(val);

        if (IS_NONE(val))
            return false;

        if (IS_INT(val))
            return AS_INT(val) != 0;

        if (IS_DOUBLE(val))
        {
            const double a = AS_DOUBLE(val);
            const double b = 0.0;
            const double epsilon = 0.00001;

            return not (std::fabs(a - b) <= epsilon * std::max({1.0, std::fabs(a), std::fabs(b)}));
        }

        return true;
    }

    // Static dispatch table definition
    OpCodeInfo VM::operations[256];
}

namespace pg
{
    VM::VM() : astPassManager(std::make_unique<AstPassManager>())
    {
        // Initialize function pointer dispatch table
        register_builtin_operations();

        // Initialize built-in classes (like Table)
        initialize_builtin_classes();

        // Reserve base pool size on startup
        pools.reserve();

        // Initialize single-character string cache for performance
        // Use small string values (inline, no heap allocation, no refcounting)
        for (int i = 0; i < 256; i++)
        {
            char singleChar = static_cast<char>(i);
            singleCharCache[i] = makeSmallStringValue(&singleChar, 1);
        }
    }

    VM::~VM()
    {
        // Free all Values stored in globals before destruction
        for (auto& cell : globalCells)
        {
            releaseAndDelete(cell);
        }

        // Clean up any remaining Values on the stack
        while (not stack.empty())
        {
            auto value = stack.pop();
            releaseAndDelete(value);
        }

        // Destroy all remaining objects in pools (including constants)
        // This is necessary to properly cleanup objects with complex destructors like ElementType
        pools.stringPool.destroyAll();
        pools.closurePool.destroyAll();
        pools.functionPool.destroyAll();
        pools.upvaluePool.destroyAll();
        pools.classPool.destroyAll();
        pools.nativeFuncPool.destroyAll();
        pools.instancePool.destroyAll();
        pools.boundMethodPool.destroyAll();
        pools.vectorPool.destroyAll();

        // Clear the interned strings map
        pools.internedStrings.clear();

        // Clear the custom pointer pool
        // Todo add a flag when registering a custom pointer type to indicate if VM should free them
        // for (auto& [typeId, ptrList] : pools.customPointerPool)
        // {
        //     for (void* ptr : ptrList)
        //     {
        //         // User is responsible for freeing custom pointers if needed
        //         // Here we just clear the pool
        //     }
        // }

        pools.customPointerPool.clear();
    }

    void VM::addAstPass(std::unique_ptr<AstPass> pass)
    {
        astPassManager->addPass(std::move(pass));
    }

    InterpretResult VM::interpretFromText(const std::string& source, bool compileOnly, const std::string& dumpByteCode)
    {
        currentFileName = "text_source";

        Lexer lexer;

        try
        {
            lexer.readFromText(source);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("VM", e.what());
            return InterpretResult::COMPILE_ERROR;
        }

        auto tokens = lexer.getTokens();

        return interpret(tokens, compileOnly, dumpByteCode);
    }

    InterpretResult VM::interpretFromFile(const std::string& filename, bool compileOnly, const std::string& dumpByteCode)
    {
        currentFileName = filename;

        Lexer lexer;

        try
        {
            lexer.readFromFile(filename);
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("VM", e.what());
            return InterpretResult::COMPILE_ERROR;
        }

        auto tokens = lexer.getTokens();

        return interpret(tokens, compileOnly, dumpByteCode);
    }

    bool VM::compileToBytecode(const std::queue<Token>& tokens, std::vector<char>& out)
    {
        std::ostringstream stream(std::ios::binary);

        bytecodeSink = &stream;
        auto result = interpret(tokens, true);
        bytecodeSink = nullptr;

        if (result != InterpretResult::OK)
            return false;

        const auto bytes = stream.str();
        out.assign(bytes.begin(), bytes.end());

        return true;
    }

    InterpretResult VM::interpret(const std::queue<Token>& tokens, bool compileOnly, const std::string& dumpByteCode)
    {
        // Record start time for pre-run profiling (everything before run())
        std::chrono::steady_clock::time_point interpretStart;
        if (profiler.isEnabled())
        {
            interpretStart = std::chrono::steady_clock::now();
        }

        if (tokens.empty())
        {
            LOG_WARNING("VM", "Empty tokens provided, nothing to execute !");
            return InterpretResult::OK;
        }

        // Todo change this
        // Reset the compiler state before compiling a new chunk
        // Both front-ends must outlive run(): their parsers hold a reference to
        // each compiled function value (allocatedFunction) until the end of this
        // call; a function a closure still holds (a global) lives on
        Compiler compiler(this);
        AstCompiler astCompiler(this);

        std::chrono::steady_clock::time_point begin = std::chrono::steady_clock::now();

        const bool useAstFrontEnd = frontEnd == FrontEnd::Ast;

        auto function = useAstFrontEnd ? astCompiler.compile(tokens) : compiler.compile(tokens);

        if (function == 0x0)
            return InterpretResult::COMPILE_ERROR;

        std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now();

#ifdef DEBUG_PROFILE_COMPILE
        std::cout << "Compilation took: "
                  << std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()
                  << " ns"
                  << std::endl;
#endif
        // LOG_INFO("VM", "Compilation took " << elapsed_seconds.count() << "s");

        // Apply bytecode optimizations and store functions for profiling
        for (auto f : useAstFrontEnd ? astCompiler.allocatedFunctions() : compiler.parser.allocatedFunction)
        {
            auto *func = asFunction(f);

            // A module imported from its .pgc is already optimized: the passes expect fresh
            // compiler output and must not run on it again. The functions nested in its
            // constants came with the file and are in no compiler's list, so decode the tree.
            if (func->precompiled)
            {
                // Compiled only, the code is not run here: whoever runs it decodes it (executeChunk)
                if (not compileOnly)
                    predecodeFunctionTree(func, this);

                if (profiler.isEnabled())
                    compiledFunctions.push_back(func);

                continue;
            }

            if (enableOptimizations and not func->chunk.code.empty())
            {
                begin = std::chrono::steady_clock::now();

                LOG_INFO("VM", "Applying bytecode optimizations");
                size_t originalSize = func->chunk.code.size();

                passManager.runAllPasses(this, func->chunk);

                size_t optimizedSize = func->chunk.code.size();

                if (optimizedSize != originalSize)
                {
                    LOG_INFO("VM", "Optimization changed bytecode size from " <<
                            originalSize << " to " << optimizedSize << " bytes");
                }

                end = std::chrono::steady_clock::now();

    #ifdef DEBUG_PROFILE_COMPILE
                std::cout << "Optimizations took: "
                        << std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()
                        << " ns"
                        << std::endl;
    #endif
            }

            if (printFinalBytecode)
            {
                disassembleChunk(this, func->chunk, func->name.empty() ? "<script>" : func->name);
                std::cout << std::endl;
            }

            // Pre-decode chunk for faster execution (compiled only, it is not run here: whoever runs
            // it decodes it, as executeChunk does)
            if (not compileOnly and not func->chunk.code.empty())
            {
                begin = std::chrono::steady_clock::now();

                LOG_INFO("VM", "Pre-decoding chunk for function: " << func->name);
                ChunkDecoder decoder;
                func->decodedChunk = decoder.decode(func->chunk, this);

                end = std::chrono::steady_clock::now();

#ifdef DEBUG_PROFILE_COMPILE
                std::cout << "Chunk decoding took: "
                         << std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()
                         << " ns"
                         << std::endl;
#endif
            }

            if (profiler.isEnabled())
            {
                // Store function for profiling reports
                compiledFunctions.push_back(func);
            }
        }

        // The bytecode to a stream (compileToBytecode)
        if (bytecodeSink)
        {
            ChunkSerializer serializer;

            if (not serializer.serialize(asFunction(function)->chunk, *bytecodeSink, this))
            {
                LOG_ERROR("VM", "Failed to write the bytecode to memory");
                return InterpretResult::COMPILE_ERROR;
            }
        }

        // Optionally dump bytecode to file
        if (dumpByteCode != "")
        {
            std::ofstream outFile(dumpByteCode, std::ios::binary);
            if (outFile.is_open())
            {
                LOG_MILE("VM", "Dumping bytecode to file: " << dumpByteCode);

                ChunkSerializer serializer;
                if (not serializer.serialize(asFunction(function)->chunk, outFile, this))
                {
                    LOG_ERROR("VM", "Failed to dump bytecode to file: " << dumpByteCode);
                }

                outFile.close();
            }
            else
            {
                LOG_ERROR("VM", "Could not open file for bytecode dump: " << dumpByteCode);
            }
        }

        if (compileOnly)
        {
            return InterpretResult::OK;
        }

        try
        {
            // An interpreted script never runs again: the definitions it keeps stop being kept as it
            // ends, whatever the end, so that a later script makes its own on its first run
            struct EndOfScript
            {
                VM* vm;
                const ObjFunction* script;
                ~EndOfScript() { vm->forgetKeptConsts(script); }
            } endOfScript{this, asFunction(function)};

            // Compiled only, the script is not called: no frame is left behind
            callScript(asFunction(function), 0);

            // Freeze constant indices - all pool allocations up to this point are constants
            // Runtime allocations will have indices above these max values
            pools.freezeConstantIndices();

            // Record pre-run time if profiling is enabled (everything from start of interpret to here)
            if (profiler.isEnabled())
            {
                auto preRunEnd = std::chrono::steady_clock::now();
                auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(preRunEnd - interpretStart).count();
                profiler.recordPreRunTime(duration);
            }

#ifdef DEBUG_PROFILE_COMPILE
            begin = std::chrono::steady_clock::now();
#endif

            auto result = run();

#ifdef DEBUG_PROFILE_COMPILE
            end = std::chrono::steady_clock::now();


            std::cout << "Execution took: "
                      << std::chrono::duration_cast<std::chrono::nanoseconds>(end - begin).count()
                      << " ns"
                      << std::endl;
#endif
            return result;
        }
        catch(const std::exception& e)
        {
            LOG_ERROR("VM", e.what());

            std::cout << "          ";
            for (size_t i = 0; i < stack.size(); ++i)
            {
                std::cout << "[";
                printValue(this, stack[i]);
                std::cout << "] ";
            }
            std::cout << std::endl;

            return InterpretResult::RUNTIME_ERROR;
        }

    }

    // ============================================================================
    // Helper methods for bytecode execution
    // ============================================================================

    // Pre-decode a function and every function nested in its constants —
    // the dispatcher only knows the decoded path, so every function
    // reachable through OP_Closure must carry a DecodedChunk before it can
    // be called.
    static void predecodeFunctionTree(ObjFunction* funcObj, VM* vm)
    {
        if (funcObj->decodedChunk == nullptr and not funcObj->chunk.code.empty())
        {
            ChunkDecoder decoder;
            funcObj->decodedChunk = decoder.decode(funcObj->chunk, vm);
        }

        for (const auto& constant : funcObj->chunk.constants)
        {
            if (IS_FUNC(constant))
            {
                ObjFunction* nested = vm->asFunction(constant);
                if (nested != nullptr and nested->decodedChunk == nullptr)
                {
                    predecodeFunctionTree(nested, vm);
                }
            }
        }
    }

    InterpretResult VM::executeChunk(ObjFunction* funcObj, int argCount, const std::string& scriptName)
    {
#ifdef PROFILE
        const std::string label = scriptName.empty()
            ? (currentFileName.empty() ? std::string("script") : currentFileName)
            : scriptName;

        PROFILE_BEGIN(label + " [decode]", "Script");
#else
        (void)scriptName;
#endif

        // interpret() pre-decodes during compilation; the bytecode-file
        // entry points reach executeChunk with a fresh chunk (and fresh
        // nested-function constants) that haven't been decoded yet.
        predecodeFunctionTree(funcObj, this);

#ifdef PROFILE
        PROFILE_END(label + " [decode]", "Script");
#endif

        const int framesBefore = frameCount;
        callScript(funcObj, argCount);

        // Execute with error handling
        InterpretResult result;
        try
        {
            pools.freezeConstantIndices();

            // Note: preRunTime is not recorded here as it should be recorded
            // by the calling interpret method before calling executeChunk

#ifdef PROFILE
            // RAII so the scope closes even if run() throws
            ProfileScope _execScope(label + " [exec]", "Script");
#endif
            result = run();
        }
        catch(const std::exception& e)
        {
            LOG_ERROR("VM", "Execution error: " << e.what());
            result = InterpretResult::RUNTIME_ERROR;
        }

        if (result == InterpretResult::RUNTIME_ERROR)
            forgetFailedRun(framesBefore, funcObj);

        return result;
    }

    void VM::forgetKeptConsts(const ObjFunction* script)
    {
        if (keptConstSlots.empty())
            return;

        // The script and every function in its constants, at every depth: an imported module's marks
        // are its own function's
        std::unordered_set<const ObjFunction*> scripts;
        std::vector<const ObjFunction*> next = {script};

        while (not next.empty())
        {
            const ObjFunction* function = next.back();
            next.pop_back();

            if (not scripts.insert(function).second)
                continue;

            for (const Value& constant : function->chunk.constants)
                if (IS_FUNC(constant))
                    next.push_back(asFunction(constant));
        }

        forgetKeptConstsWhere([&scripts](const ObjFunction* owner) { return scripts.count(owner) != 0; });
    }

    void VM::callScript(ObjFunction* funcObj, int argCount)
    {
        // The script's closure, made before the freeze: a constant, it is never deleted, not even by
        // a stack reset while its frame runs (a function called from a native that stopped on an
        // error). So it holds no reference to its function: the one taken is given back, the
        // compile's (~CParser) or cleanupFunction's is the last
        auto closureValue = createClosure(funcObj);
        pools.releaseConstant(makeFunctionValue(funcObj));

        push(closureValue);
        call(asClosure(closureValue), argCount);
    }

    void VM::cleanupFunction(ObjFunction* funcObj)
    {
        // Its names and constants go: what the field caches learned by their addresses goes too
        forgetFieldCaches();

        // What its `const`s kept: a script prepared anew on this VM makes them again
        forgetKeptConsts(funcObj);

        // Clean up: release the chunk constants before destroying the function
        // The constants array contains Values that point to heap objects (strings, etc.)
        // A frozen constant's count is immortal: releaseConstant gives back what it held when it was
        // frozen, which releaseValue never touches
        // A function in them is the function's to release, as it goes (deleteValue)
        for (const auto& constant : funcObj->chunk.constants)
        {
            if (requiresRefCount(constant) and not IS_FUNC(constant) and pools.releaseConstant(constant))
                deleteValue(constant);
        }

        // Clean up: release the function to free the chunk's vectors, as the closures made of it
        // count: one still held by something keeps it until that goes
        if (pools.releaseConstant(makeFunctionValue(funcObj)))
            deleteValue(makeFunctionValue(funcObj));
    }

    // ============================================================================
    // Public interpret methods
    // ============================================================================

    InterpretResult VM::interpretFromBytecodeFile(const std::string& filename)
    {
        // Record start time for pre-run profiling
        std::chrono::steady_clock::time_point interpretStart;
        if (profiler.isEnabled())
        {
            interpretStart = std::chrono::steady_clock::now();
        }

        if (filename.empty())
        {
            LOG_WARNING("VM", "No file specified, nothing to execute !");
            return InterpretResult::OK;
        }

        currentFileName = filename;

        Chunk chunk;

        ChunkSerializer serializer;
        if (not serializer.deserializeFromFile(chunk, filename, this))
        {
            LOG_ERROR("VM", "Failed to load bytecode from file: " << filename);
            return InterpretResult::COMPILE_ERROR;
        }

        // Load all native modules that were imported during compilation
        for (const std::string& moduleName : chunk.importedModules)
        {
            if (not replayImport(moduleName))
            {
                LOG_WARNING("VM", "Failed to load imported module '" << moduleName << "' from bytecode file");
            }
        }

        // Create function from deserialized chunk
        auto function = createFunction();
        ObjFunction* funcObj = asFunction(function);
        funcObj->chunk = chunk;

        // Record pre-run time if profiling is enabled
        if (profiler.isEnabled())
        {
            auto preRunEnd = std::chrono::steady_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(preRunEnd - interpretStart).count();
            profiler.recordPreRunTime(duration);
        }

        // Execute and cleanup
        InterpretResult result = executeChunk(funcObj, 0);
        cleanupFunction(funcObj);

        return result;
    }

    ObjFunction* VM::deserializeCachedBytecode(const std::vector<char>& cachedBytecode, const std::string& scriptName)
    {
        if (cachedBytecode.empty())
        {
            LOG_WARNING("VM", "Bytecode is empty, nothing to load !");
            return nullptr;
        }

        if (not scriptName.empty())
            currentFileName = scriptName;

        // Deserialize from cached memory (NO FILE I/O!)
        std::istringstream bytecodeStream(std::string(cachedBytecode.begin(), cachedBytecode.end()), std::ios::binary);

        Chunk chunk;
        if (not ChunkSerializer::deserialize(chunk, bytecodeStream, this))
        {
            LOG_ERROR("VM", "Failed to deserialize cached bytecode");
            return nullptr;
        }

        // Load all native modules that were imported during compilation
        for (const std::string& moduleName : chunk.importedModules)
        {
            if (not replayImport(moduleName))
            {
                LOG_WARNING("VM", "Failed to load imported module '" << moduleName << "' from cached bytecode");
            }
        }

        // Create function from deserialized chunk
        auto function = createFunction();
        ObjFunction* funcObj = asFunction(function);
        funcObj->chunk = chunk;

        return funcObj;
    }

    InterpretResult VM::interpretFromCachedBytecode(const std::vector<char>& cachedBytecode, int argCount, const std::string& scriptName)
    {
        // Record start time for pre-run profiling
        std::chrono::steady_clock::time_point interpretStart;
        if (profiler.isEnabled())
        {
            interpretStart = std::chrono::steady_clock::now();
        }

#ifdef PROFILE
        const std::string label = scriptName.empty() ? std::string("script") : scriptName;
        PROFILE_BEGIN(label + " [deserialize]", "Script");
#endif

        ObjFunction* funcObj = deserializeCachedBytecode(cachedBytecode, scriptName);

#ifdef PROFILE
        PROFILE_END(label + " [deserialize]", "Script");
#endif

        if (funcObj == nullptr)
            return cachedBytecode.empty() ? InterpretResult::OK : InterpretResult::COMPILE_ERROR;

        // Record pre-run time if profiling is enabled
        if (profiler.isEnabled())
        {
            auto preRunEnd = std::chrono::steady_clock::now();
            auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(preRunEnd - interpretStart).count();
            profiler.recordPreRunTime(duration);
        }

        InterpretResult result = executeChunk(funcObj, argCount, scriptName);
        cleanupFunction(funcObj);
        return result;
    }

    // ------------------------------------------------------------------------
    // Persistent-VM fast path: prepare a cached script ONCE, then run it many
    // times without re-deserializing, re-decoding or re-freezing constants.
    //
    // The one-shot interpretFromCachedBytecode above pays deserialize + decode
    // on EVERY call (the bulk of a per-frame hook's cost). For systems that run
    // the same script every frame / event, prepareCachedFunction() does that
    // work once on a long-lived VM and runPreparedFunction() only executes.
    // ------------------------------------------------------------------------
    ObjFunction* VM::prepareCachedFunction(const std::vector<char>& cachedBytecode, const std::string& scriptName)
    {
        ObjFunction* funcObj = deserializeCachedBytecode(cachedBytecode, scriptName);
        if (funcObj == nullptr)
            return nullptr;

        // Decode now (not lazily on first run) so the freeze line below covers
        // every object the script's code references as a constant.
        predecodeFunctionTree(funcObj, this);

        // Freeze the constant line ONCE. Everything allocated so far — native
        // modules, globals, this function's constants and decoded chunk — is
        // now treated as a non-ref-counted constant. Per-run temporaries
        // (event / sysData / deltaTime tables) allocated by later runs stay
        // ref-counted and are reclaimed between runs, instead of leaking as
        // frozen constants (which is what re-freezing on every run would do).
        pools.freezeConstantIndices();

        return funcObj;
    }

    // This need prepare cached function to be called beforehand
    InterpretResult VM::runPreparedFunction(ObjFunction* funcObj, int argCount, const std::string& scriptName)
    {
        // todo add a flag to see if prepare was called before this 
        if (funcObj == nullptr)
            return InterpretResult::COMPILE_ERROR;

        if (not scriptName.empty())
            currentFileName = scriptName;

        // Like executeChunk, but WITHOUT predecode (done in prepare) and
        // WITHOUT freezeConstantIndices (done once in prepare).
        auto closureValue = createClosure(funcObj);
        Closure* closure = asClosure(closureValue);
        push(closureValue);

        const int framesBefore = frameCount;
        call(closure, argCount);

        InterpretResult result;
        try
        {
#ifdef PROFILE
            const std::string label = scriptName.empty()
                ? (currentFileName.empty() ? std::string("script") : currentFileName)
                : scriptName;
            ProfileScope _execScope(label + " [exec]", "Script");
#endif
            result = run();
        }
        catch (const std::exception& e)
        {
            LOG_ERROR("VM", "Execution error: " << e.what());
            // Keep the persistent VM usable for the next run.
            resetStack();
            result = InterpretResult::RUNTIME_ERROR;
        }

        if (result == InterpretResult::RUNTIME_ERROR)
            forgetFailedRun(framesBefore, funcObj);

        return result;
    }

    InterpretResult VM::run()
    {
        // Set currentFrame to point to the topmost frame
        currentFrame = &frames[frameCount - 1];

        if (currentFrame->closure->function->chunk.code.empty())
            return InterpretResult::OK;

        // Every chunk reachable here has been pre-decoded — interpret() does
        // it during compilation, executeChunk() does it before dispatch.
        // The legacy bytecode interpreter loop has been removed; this is now
        // just an entry-point shim onto the decoded dispatcher.
        return runDecoded(currentFrame->closure->function->decodedChunk);
    }

    // ============================================================================
    // DECODED CHUNK EXECUTION - Fast path with pre-decoded instructions
    // ============================================================================
    // This is the optimized execution path that runs from pre-decoded chunks.
    // Benefits:
    // - No instruction fetch overhead (operands pre-extracted)
    // - No opcode decode (handler pre-resolved)
    // - No operand extraction (already done at load time)
    // - Direct execution from decoded instruction array
    // ============================================================================

    InterpretResult VM::runDecoded(DecodedChunk *decoded)
    {
        // Branch once on the profiler flag so the hot loop below is
        // instantiated without any profiling code when it is off (-p not set).
        if (profiler.isEnabled())
            return runDecodedImpl<true>(decoded);

        return runDecodedImpl<false>(decoded);
    }

    template <bool ProfileEnabled>
    InterpretResult VM::runDecodedImpl(DecodedChunk *decoded)
    {
        if (decoded == nullptr or decoded->instructions.empty())
            return InterpretResult::OK;

        // The instruction pointer lives in a register: each handler returns
        // the next instruction to execute (`&instr + 1` to fall through, a
        // pre-resolved jumpTargetPtr to jump, the callee's first instruction
        // on a frame push, the frame's callerResume on return). No per-
        // instruction VM-memory traffic for sequencing.
        const DecodedInstruction* instr = decoded->instructions.data();

        // If we're resuming mid-function (nested executeChunk entered from a
        // native while a frame is partially executed), map ip back to the
        // decoded instruction.
        uint8_t* startingIp = currentFrame->closure->function->chunk.code.data();
        if (currentFrame->ip != startingIp)
        {
            instr = decoded->instructions.data()
                  + decoded->findInstructionIndex(currentFrame->ip - startingIp);
        }

        // A handler that wants to stop execution (final OP_Return, runtime
        // error, synthetic halt) calls vm_return(result) and returns
        // nullptr; everything else returns the next instruction. The null
        // test is a perfectly-predicted branch — no setjmp/longjmp, so
        // nested runDecoded calls (natives re-entering the VM) each unwind
        // their own loop cleanly.
        exit_result = InterpretResult::OK;
        errorTraceDue = false;

        struct Dispatching
        {
            int& depth;
            explicit Dispatching(int& depth) : depth(depth) { ++depth; }
            ~Dispatching() { --depth; }
        } dispatching(dispatchDepth);

        // The instruction dispatched last, for where a handler giving up stopped
        const DecodedInstruction* ran = instr;

        // A handler that throws leaves `instr` on the instruction that threw: the error says where
        try
        {
            while (instr)
            {
#ifdef DEBUG_TRACE_EXECUTION
                // Cold metadata lives in the owning chunk's parallel array;
                // currentFrame always owns the instruction being dispatched.
                {
                    const DecodedChunk* traceDecoded = currentFrame->closure->function->decodedChunk;
                    const size_t traceOffset =
                        traceDecoded->meta[instr - traceDecoded->instructions.data()].bytecodeOffset;

                    // Update currentFrame->ip for debug output
                    const Chunk& traceChunk = currentFrame->closure->function->chunk;
                    currentFrame->ip = const_cast<uint8_t*>(traceChunk.code.data()) + traceOffset;

                    std::cout << "          ";
                    for (size_t i = 0; i < stack.size(); ++i)
                    {
                        std::cout << "[";
                        printValue(this, stack[i]);
                        std::cout << "] ";
                    }
                    std::cout << std::endl;
                    // The synthetic halt's bytecodeOffset is one past the end.
                    if (traceOffset < traceChunk.code.size())
                        disassembleInstruction(this, traceChunk, traceOffset);
                }
#endif
                if constexpr (ProfileEnabled)
                {
                    // Snapshot before dispatch: the handler may switch frames
                    // and the call itself overwrites instr. Cold metadata comes
                    // from the owning chunk's parallel array.
                    const DecodedChunk* ownerDecoded = currentFrame->closure->function->decodedChunk;
                    const DecodedInstructionMeta& meta =
                        ownerDecoded->meta[instr - ownerDecoded->instructions.data()];

                    const void* chunkPtr = &currentFrame->closure->function->chunk;
                    const std::string& functionName = currentFrame->closure->function->name;
                    const std::string& sourceFile = currentFrame->closure->function->sourceFile;
                    const int line = meta.lineNumber;
                    const uint8_t opcode = meta.originalOpcode;
                    const size_t  offset = meta.bytecodeOffset;
                    // Fused instructions report their own name (FUSED_…); plain
                    // ones use the opcode name.
                    const std::string& opcodeName = (meta.fusedName != nullptr)
                        ? *meta.fusedName
                        : opcodeToString(static_cast<OpCode>(opcode));

                    auto startTime = std::chrono::high_resolution_clock::now();
                    ran = instr;
                    instr = instr->decodedHandler(this, *instr);
                    auto endTime = std::chrono::high_resolution_clock::now();
                    auto duration = std::chrono::duration_cast<std::chrono::nanoseconds>(endTime - startTime).count();

                    profiler.recordInstruction(chunkPtr, functionName, offset,
                                               opcode, opcodeName, duration, sourceFile, line);
                }
                else
                {
                    ran = instr;
                    instr = instr->decodedHandler(this, *instr);
                }
            }

            // A handler gave up on a runtimeError: it stopped on the instruction that ran last
            if (errorTraceDue)
            {
                errorTraceDue = false;

                if (exit_result == InterpretResult::RUNTIME_ERROR)
                {
                    const std::string where = whereStopped(ran);

                    if (not where.empty())
                        LOG_ERROR("VM", where.substr(1));
                }

                resetStack();
            }
        }
        catch (const ScriptError&)
        {
            // A run nested in this one already said where
            throw;
        }
        catch (const std::exception& e)
        {
            throw ScriptError(e.what() + whereStopped(instr));
        }

        return exit_result;
    }

    std::string VM::whereStopped(const DecodedInstruction* at) const
    {
        std::string where;

        for (int i = frameCount - 1; i >= 0; --i)
        {
            const ObjFunction* function = frames[i].closure->function;
            const DecodedChunk* decoded = function->decodedChunk;
            const std::string name = function->name.empty() ? "script" : function->name;

            // A handler that pushed a frame and threw stopped in the caller: the frame has no line yet
            if (decoded != nullptr and at >= decoded->instructions.data()
                and at < decoded->instructions.data() + decoded->instructions.size())
            {
                const int line = decoded->meta[at - decoded->instructions.data()].lineNumber;

                where += "\n[line " + (line < 0 ? std::string("?") : std::to_string(line)) + "] in " + name;
            }
            else
                where += "\n[line ?] in " + name;

            // The caller stopped on the call, the one before where it resumes
            at = frames[i].callerResume != nullptr ? untagged(frames[i].callerResume) - 1 : nullptr;
        }

        return where;
    }

    // Operation handler implementations
    const DecodedInstruction* op_constant_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Use pre-resolved constant pointer (no index lookup needed!)
        vm->push(*instr.constantPtr);
        return &instr + 1;
    }

    const DecodedInstruction* op_long_constant_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Use pre-resolved constant pointer (no index lookup needed!)
        vm->push(*instr.constantPtr);
        return &instr + 1;
    }

    const DecodedInstruction* op_get_local_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // slot is uint8_t so it's already in 0..255. Well-formed bytecode from
        // the compiler doesn't emit 255; assert in debug, no branch in release.
        uint8_t slot = instr.operands.byte;
        assert(slot < 255 and "Local variable slot out of range");

        // retainValue early-returns for primitives (no refcount needed), so
        // unconditionally calling it avoids a duplicate requiresRefCount check
        // on the heap path while keeping the int/double path branch-equivalent.
        vm->push(vm->retainValue(vm->currentFrame->slots[slot]));
        return &instr + 1;
    }

    const DecodedInstruction* op_set_local_decoded(VM* vm, const DecodedInstruction& instr)
    {
        uint8_t slot = instr.operands.byte;
        assert(slot < 255 and "Local variable slot out of range");

        Value newValue = vm->peek(0);
        Value oldValue = vm->currentFrame->slots[slot];

        // retainValue is inline and early-returns for primitives, so the
        // unconditional call costs the same on the int path as the explicit
        // branch would, while saving a duplicate requiresRefCount call on
        // the heap path.
        vm->currentFrame->slots[slot] = vm->retainValue(newValue);

        if (requiresRefCount(oldValue))
        {
            vm->releaseAndDelete(oldValue);
        }
        return &instr + 1;
    }

    // OP_Set_Local_Pop: peephole fusion of OP_Set_Local + OP_Pop, which the
    // compiler emits for every assignment statement. Set_Local leaves the value
    // on the stack (so `var x = expr` can return it); the trailing Pop drops
    // it. Fusing into one op removes a full dispatch per assignment.
    //
    // Semantic difference vs Set_Local: instead of peek + leave-on-stack, we
    // pop. The slot's old value still needs to be released; the popped new
    // value's refcount was already incremented when it was pushed (and the
    // slot now owns that reference), so no retain is needed — we just move it.
    const DecodedInstruction* op_set_local_pop_decoded(VM* vm, const DecodedInstruction& instr)
    {
        uint8_t slot = instr.operands.byte;

        Value newValue = vm->pop();
        Value oldValue = vm->currentFrame->slots[slot];

        vm->currentFrame->slots[slot] = newValue;

        if (requiresRefCount(oldValue))
        {
            vm->releaseAndDelete(oldValue);
        }
        return &instr + 1;
    }

    // returnFull: tears down the returning frame and, on a non-final
    // return, hands the dispatch loop the caller's resume instruction
    // (captured at frame-push time). Every return op_return_decoded does not take itself
    [[gnu::noinline]] static const DecodedInstruction* returnFull(VM* vm, const DecodedInstruction&)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Nothing in the stack for return.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);

            return nullptr;
        }
#endif
        // Snapshot the resume instruction from the callee frame BEFORE the
        // frame teardown below decrements frameCount and restores
        // currentFrame to the caller.
        const DecodedInstruction* resume = vm->currentFrame->callerResume;

        auto value = vm->pop();

        // Save callee's stackBase (where caller's stack ended) before we dec frame count
        Value* calleeStackBase = vm->currentFrame->stackBase;

        // Most returns have no upvalue open: closeUpvalues is not called for nothing
        if (vm->openUpvalues != nullptr)
            vm->closeUpvalues(vm->currentFrame->slots);

        vm->frameCount--;

        if (vm->frameCount == 0)
        {
            vm->releaseAndDelete(value);

            auto finalValue = vm->pop();
            vm->releaseAndDelete(finalValue);
            vm->vm_return(InterpretResult::OK);

            return nullptr;
        }

        // Restore previous frame
        vm->currentFrame = &vm->frames[vm->frameCount - 1];

        // Truncate stack to the callee's stackBase position
        // This removes the function/receiver + args + locals.
        // Walk top-down, releasing each slot (releaseAndDelete is a no-op
        // for primitives), then drop stack_top in one store. Saves the
        // per-slot bounds check / size() reload that the old while-loop
        // ran for every truncated value.
        const size_t stackTruncatePosition = calleeStackBase - vm->stack.data();
        Value*       slot                  = vm->stack.data() + vm->stack.size();
        Value* const end                   = vm->stack.data() + stackTruncatePosition;
        while (slot > end)
        {
            --slot;
            vm->releaseAndDelete(*slot);
        }

        vm->stack.truncateTo(stackTruncatePosition);

        if (dropsResult(resume)) [[unlikely]]
        {
            vm->releaseAndDelete(value);
            return untagged(resume);
        }

        vm->push(value);

        // If we reach here, frameCount > 0 (the frameCount == 0 path above
        // records the result and exits the dispatch loop). currentFrame is
        // already the caller; resume it at the captured instruction.
        return resume;
    }

    // A return to a caller that keeps the result, no upvalue open, and no slot of the frame holding
    // the last reference to its value: the counts lowered in place, nothing called, so the handler
    // saves no register. A slot that would be freed hands the rest to returnFull, the slots above it
    // already released and taken off the stack, the result moved down to just above it
    const DecodedInstruction* op_return_decoded(VM* vm, const DecodedInstruction& instr)
    {
        CallFrame* const frame = vm->currentFrame;
        const DecodedInstruction* const resume = frame->callerResume;

        if (vm->openUpvalues != nullptr or vm->frameCount == 1 or dropsResult(resume)) [[unlikely]]
            return returnFull(vm, instr);

        Value* const data = vm->stack.data();
        Value* const base = frame->stackBase;
        Value* slot = data + vm->stack.size() - 1;
        const Value result = *slot;

        while (slot > base)
        {
            --slot;

            if (not requiresRefCount(*slot))
                continue;

            uint32_t& count = vm->pools.countOf(*slot);

            if (count == 1)
            {
                slot[1] = result;
                vm->stack.truncateTo(static_cast<size_t>(slot + 2 - data));

                return returnFull(vm, instr);
            }

            // Not an immortal count, nor one at 0 (releaseValue leaves both)
            if (count - 1u < VMPools::immortalCount - 1u)
                --count;
        }

        *base = result;
        vm->stack.truncateTo(static_cast<size_t>(base + 1 - data));

        vm->frameCount--;
        vm->currentFrame = &vm->frames[vm->frameCount - 1];

        return resume;
    }

    // op_call_decoded: self-managing decoded variant of OP_Call. Reads
    // argCount directly from the pre-decoded instruction (no *ip++).
    // Native calls fall through; closure/bound calls switch to the callee's
    // decoded instructions via completeDecodedFrameSwitch.
    // Every call op_call_decoded does not take itself: a native, a class, a bound method, a wrong
    // count of arguments, a call too deep
    [[gnu::noinline]] static const DecodedInstruction* callNotPlain(VM* vm, const DecodedInstruction& instr)
    {
        int argCount = instr.operands.byte;

        Value function = vm->peek(argCount);

        // Resume point for op_return_decoded, captured into the new frame
        // by call()/callBound() if one is pushed.
        vm->pendingCallResume = &instr + 1;

        const int frameCountBefore = vm->frameCount;

        if (not vm->callValue(function, argCount))
        {
            vm->runtimeError("Cannot call function");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        return vm->completeDecodedFrameSwitch(frameCountBefore, &instr + 1);
    }

    // A script function with the right count of arguments and room for its frame pushes the frame
    // here, as VM::call does, and runs from its first instruction: no callValue, no call, no
    // completeDecodedFrameSwitch on the way. The shared closure of a function without upvalues is
    // learned by the call (CallCache)
    [[gnu::noinline]] static const DecodedInstruction* callUncached(VM* vm, const DecodedInstruction& instr)
    {
        const int argCount = instr.operands.byte;
        const Value function = vm->peek(argCount);

        if (IS_CLOSURE(function))
        {
            Closure* closure = vm->asClosure(function);

            if (argCount == closure->function->arity and vm->frameCount != FRAMES_MAX
                and vm->stack.size() + FRAME_ROOM <= IndexableStack::capacity)
            {
                if (closure->function->sharedClosure == function)
                {
                    CallCache* cache = instr.callCache;

                    cache->callee = function;
                    cache->closure = closure;
                    cache->ip = closure->function->chunk.code.data();
                    cache->entry = closure->function->decodedChunk->instructions.data();
                }

                CallFrame* frame = &vm->frames[vm->frameCount++];

                frame->closure = closure;
                frame->ip = closure->function->chunk.code.data();
                frame->slots = vm->stack.data() + vm->stack.size() - argCount;
                frame->stackBase = frame->slots - 1;
                frame->callerResume = &instr + 1;

                vm->currentFrame = frame;
                return closure->function->decodedChunk->instructions.data();
            }
        }

        return callNotPlain(vm, instr);
    }

    // The function the call learned, called again: the frame pushed from the cache
    const DecodedInstruction* op_call_decoded(VM* vm, const DecodedInstruction& instr)
    {
        const int argCount = instr.operands.byte;
        const Value function = vm->peek(argCount);
        const CallCache* cache = instr.callCache;

        if (function == cache->callee and vm->frameCount != FRAMES_MAX
            and vm->stack.size() + FRAME_ROOM <= IndexableStack::capacity)
        {
            CallFrame* frame = &vm->frames[vm->frameCount++];

            frame->closure = cache->closure;
            frame->ip = cache->ip;
            frame->slots = vm->stack.data() + vm->stack.size() - argCount;
            frame->stackBase = frame->slots - 1;
            frame->callerResume = &instr + 1;

            vm->currentFrame = frame;
            return cache->entry;
        }

        return callUncached(vm, instr);
    }

    const DecodedInstruction* op_debug_print_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Nothing to print from the stack.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto value = vm->pop();

        if (IS_FUNC(value))
        {
            ObjFunction* func = vm->asFunction(value);
            if (func != nullptr)
            {
                vm->testOutput += "<" + func->name + ">\n";
            }
            else
            {
                vm->testOutput += "<script>\n";
            }
            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        if (IS_CLASS(value))
        {
            Klass* klass = vm->asClass(value);
            if (klass != nullptr)
            {
                vm->testOutput += "<class " + klass->name + ">\n";
            }
            else
            {
                vm->testOutput += "<null class>\n";
            }
            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        if (IS_INSTANCE(value))
        {
            ObjInstance* instance = vm->asInstance(value);

            if (instance != nullptr && instance->klass != nullptr)
            {
                vm->testOutput += "<instance of " + instance->klass->name + ">\n";
            }
            else
            {
                vm->testOutput += "<null instance>\n";
            }

            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        if (IS_BOUND_METHOD(value))
        {
            ObjBoundMethod* boundMethod = vm->asBoundMethod(value);

            if (boundMethod != nullptr && boundMethod->method != nullptr && boundMethod->method->function != nullptr)
            {
                vm->testOutput += "<bound method " + boundMethod->method->function->name + ">\n";
            }
            else
            {
                vm->testOutput += "<null bound method>\n";
            }

            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        if (IS_CLOSURE(value))
        {
            Closure* closure = vm->asClosure(value);

            if (closure != nullptr && closure->function != nullptr)
            {
                vm->testOutput += "<closure " + closure->function->name + ">\n";
            }
            else
            {
                vm->testOutput += "<null closure>\n";
            }

            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        if (IS_VECTOR(value))
        {
            ObjVector* vector = vm->asVector(value);

            if (vector != nullptr)
            {
                vm->testOutput += "<vector size=" + std::to_string(vector->fields.size()) + ">\n";
            }
            else
            {
                vm->testOutput += "<null vector>\n";
            }

            vm->releaseAndDelete(value);
            return &instr + 1;
        }

        // For testing: append to testOutput buffer instead of stdout
        // Handle integers directly to avoid 32-bit truncation in ElementType
        if (IS_INT(value))
        {
            int64_t val = AS_INT(value);
            vm->testOutput += std::to_string(val) + "\n";
        }
        else if (IS_NONE(value))
        {
            vm->testOutput += "none\n";
        }
        else
        {
            ElementType elem = vm->valueToElement(value);
            vm->testOutput += elem.toString() + "\n";
        }
        vm->releaseAndDelete(value);
        return &instr + 1;
    }

    // Decoded jump-if-false variants. The false-branch target pointer is
    // baked into instr.jumpTargetPtr by resolveJumpTargets; the true branch
    // falls through to the next instruction.

    const DecodedInstruction* op_jump_if_false_decoded(VM* vm, const DecodedInstruction& instr)
    {
        if (not isValueTrue(vm->peek()))
            return instr.jumpTargetPtr;

        return &instr + 1;
    }

    const DecodedInstruction* op_jump_if_false_popping_decoded(VM* vm, const DecodedInstruction& instr)
    {
        Value condition = vm->pop();

        const DecodedInstruction* next =
            isValueTrue(condition) ? &instr + 1 : instr.jumpTargetPtr;

        if (requiresRefCount(condition))
            vm->releaseAndDelete(condition);

        return next;
    }

    const DecodedInstruction* op_long_jump_if_false_decoded(VM* vm, const DecodedInstruction& instr)
    {
        if (not isValueTrue(vm->peek()))
            return instr.jumpTargetPtr;

        return &instr + 1;
    }

    const DecodedInstruction* op_long_jump_if_false_popping_decoded(VM* vm, const DecodedInstruction& instr)
    {
        Value condition = vm->pop();

        const DecodedInstruction* next =
            isValueTrue(condition) ? &instr + 1 : instr.jumpTargetPtr;

        if (requiresRefCount(condition))
            vm->releaseAndDelete(condition);

        return next;
    }

    // Decoded jump-if-true variants used by the loop-rotation pass. The
    // target pointer (baked in by resolveJumpTargets) is the loop body, sitting
    // BACKWARD from this instruction; the condition is always consumed.

    const DecodedInstruction* op_jump_if_true_popping_decoded(VM* vm, const DecodedInstruction& instr)
    {
        Value condition = vm->pop();

        const DecodedInstruction* next =
            isValueTrue(condition) ? instr.jumpTargetPtr : &instr + 1;

        if (requiresRefCount(condition))
            vm->releaseAndDelete(condition);

        return next;
    }

    const DecodedInstruction* op_long_jump_if_true_popping_decoded(VM* vm, const DecodedInstruction& instr)
    {
        Value condition = vm->pop();

        const DecodedInstruction* next =
            isValueTrue(condition) ? instr.jumpTargetPtr : &instr + 1;

        if (requiresRefCount(condition))
            vm->releaseAndDelete(condition);

        return next;
    }

    const DecodedInstruction* op_jump_decoded(VM*, const DecodedInstruction& instr)
    {
        // Pre-resolved target pointer baked in by resolveJumpTargets.
        return instr.jumpTargetPtr;
    }

    const DecodedInstruction* op_loop_decoded(VM*, const DecodedInstruction& instr)
    {
        // Pre-resolved target pointer baked in by resolveJumpTargets.
        return instr.jumpTargetPtr;
    }

    const DecodedInstruction* op_short_int_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Operand already pre-extracted by the chunk decoder.
        vm->push(makeIntValue(instr.operands.byte));
        return &instr + 1;
    }

    const DecodedInstruction* op_define_constant_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Slot pre-resolved at decode time (operands.dword); the constant value
        // to define is pre-resolved into constantPtr. No name lookup at runtime.
        auto& cell = vm->globalCells[instr.operands.dword];

        // Releasing an undefined cell is a no-op, it is not refcounted
        vm->releaseAndDelete(cell);
        cell = vm->retainValue(*instr.constantPtr);
        return &instr + 1;
    }

    // ========================================================================
    // Module Operations
    // ========================================================================

    // op_import builds an external VM and replays interpret — no per-
    // instruction operands to extract.
    const DecodedInstruction* op_import_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Stack underflow on import.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        // Pop the module name from the stack
        auto moduleNameValue = vm->pop();

        // Convert to string
        if (not IS_STRING(moduleNameValue))
        {
            vm->releaseAndDelete(moduleNameValue);
            vm->runtimeError("Import module name must be a string.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        std::string moduleName = vm->asString(moduleNameValue);
        vm->releaseAndDelete(moduleNameValue);

        // TODO: Implement the full import logic:
        // 1. Check for moduleName.pgc in cache
        // 2. If not found, check for moduleName.pg in folder paths
        // 3. If found, compile and cache
        // 4. If not found, check for native module
        // 5. Load module exports into global scope

        // For now, just log that we're importing
        LOG_INFO("VM", "Import requested for module: " << moduleName);

        VM importerVm;
        importerVm.interpretFromFile(moduleName + ".pg", false, moduleName + ".pgc");

        for (const auto& [globalName, slot] : importerVm.globalSlots)
        {
            const Value srcValue = importerVm.globalCells[slot];
            if (IS_UNDEFINED(srcValue))
                continue;

            // Skip special globals
            if (globalName == "__Table")
            {
                continue;
            }
            else if (IS_INT(srcValue) or IS_BOOL(srcValue) or IS_DOUBLE(srcValue) or IS_NONE(srcValue))
            {
                LOG_INFO("VM", "Importing primitive global: " << globalName);
                // Primitives can be copied directly
                vm->defineGlobal(globalName, srcValue);
            }
            else if (IS_FUNC(srcValue))
            {
                LOG_INFO("VM", "Importing function global: " << globalName);
                // Functions need to be converted to closures in the current VM
                ObjFunction* func = importerVm.asFunction(srcValue);
                Value closureVal = vm->createClosure(func);
                vm->defineGlobal(globalName, closureVal);
            }
            else if (IS_CLOSURE(srcValue))
            {
                LOG_INFO("VM", "Importing closure global: " << globalName);
                // Closures need to be recreated in the current VM
                Closure* closure = importerVm.asClosure(srcValue);
                for (size_t i = 0; i < closure->upvalues.size(); i++)
                {
                    vm->createUpvalue(closure->upvalues[i]->location);
                }
                Value newClosureVal = vm->createClosure(closure->function);
                vm->defineGlobal(globalName, newClosureVal);
            }
            else if (IS_STRING(srcValue))
            {
                LOG_INFO("VM", "Importing string global: " << globalName);
                // Strings need to be recreated in the current VM
                std::string str = importerVm.asString(srcValue);
                Value newStrVal = vm->createString(str);
                vm->defineGlobal(globalName, newStrVal);
            }
            else
            {
                LOG_INFO("VM", "Importing global '" << globalName << "' of unsupported type: " << valueTypeName(srcValue));
            }

            LOG_INFO("VM", "Importing global: " << globalName);
        }

        for (const auto& [globalName, slot] : vm->globalSlots)
        {
            LOG_INFO("VM", "Post-import global: " << globalName);
        }
        return &instr + 1;
    }

    void VM::printAllFunctionsBytecodeWithPerformance()
    {
        if (!profiler.isEnabled())
        {
            LOG_WARNING("VM_Profiling", "Profiling is not enabled. Call enableProfiling() before running the VM.");

            return;
        }

        if (compiledFunctions.empty())
        {
            std::cout << "No functions have been compiled yet." << std::endl;
            return;
        }

        std::cout << "\n========================================" << std::endl;
        std::cout << "Bytecode with Performance - All Functions" << std::endl;
        std::cout << "========================================\n" << std::endl;

        for (const auto* func : compiledFunctions)
        {
            std::string funcName = func->name.empty() ? "<script>" : func->name;
            profiler.printBytecodeWithPerformance(funcName);
        }
    }

    // ---------------------------------------------------------------------
    // Proper decoded handlers for the previously-wrapped vm_core.cpp ops.
    // Operands come from the pre-extracted DecodedInstruction rather than
    // *ip++; bodies otherwise mirror their legacy counterparts.
    // ---------------------------------------------------------------------

    // Zero-operand ops: body identical to the legacy handler.

    const DecodedInstruction* op_pop_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Nothing to pop from the stack.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto value = vm->pop();
        if (requiresRefCount(value))
        {
            vm->releaseAndDelete(value);
        }
        return &instr + 1;
    }

    const DecodedInstruction* op_close_upvalue_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Stack underflow on closing upvalue.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        vm->closeUpvalues(&vm->stack[vm->stack.size() - 1]);
        auto value = vm->pop();
        vm->releaseAndDelete(value);
        return &instr + 1;
    }

    const DecodedInstruction* op_get_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Not enough values on stack for variable retrieval.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto nameValue = vm->peek();

        if (not IS_STRING(nameValue))
        {
            vm->releaseAndDelete(nameValue);
            vm->pop();
            return vm->raiseError("Global variable name must be a litteral.");
        }

        auto name = vm->asString(nameValue);

        const Value global = vm->findGlobal(name);
        if (IS_UNDEFINED(global))
        {
            vm->releaseAndDelete(nameValue);
            vm->pop();
            return vm->raiseError("Undefined global variable '" + name + "'.");
        }

        vm->changeTop(vm->retainValue(global));
        vm->releaseAndDelete(nameValue);
        return &instr + 1;
    }

    const DecodedInstruction* op_set_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.size() < 2)
        {
            vm->runtimeError("Not enough values on stack for variable assignment.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto nameValue = vm->pop();
        auto value = vm->peek();
        auto name = vm->valueToElement(nameValue);

        if (not name.isLitteral())
        {
            vm->releaseAndDelete(nameValue);
            return vm->raiseError("Global variable name must be a litteral.");
        }

        Value& cell = vm->globalCells[vm->globalSlot(name.toString())];
        if (IS_UNDEFINED(cell))
        {
            vm->releaseAndDelete(nameValue);
            return vm->raiseError("Undefined global variable '" + name.toString() + "'.");
        }

        vm->releaseAndDelete(cell);
        cell = vm->retainValue(value);
        vm->releaseAndDelete(nameValue);
        return &instr + 1;
    }

    const DecodedInstruction* op_define_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.size() < 2)
        {
            vm->runtimeError("Not enough values on stack for variable definition.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto nameValue = vm->pop();
        auto name = vm->valueToElement(nameValue);
        auto value = vm->pop();

        if (not name.isLitteral())
        {
            vm->releaseAndDelete(nameValue);
            vm->releaseAndDelete(value);
            return vm->raiseError("Global variable name must be a litteral.");
        }

        vm->defineGlobal(name.toString(), vm->retainValue(value));
        vm->releaseAndDelete(nameValue);
        vm->releaseAndDelete(value);
        return &instr + 1;
    }

    // `const name = ...` or a kept `fun` at the top of a script: whether its value is still to be
    // made (the first run of the script on this VM) or kept from an earlier run of it. What stood in
    // the global before, a native of an import, the host's or another script's, does not count: the
    // first run defines over it, as a plain definition does
    const DecodedInstruction* op_global_missing_decoded(VM* vm, const DecodedInstruction& instr)
    {
        auto nameValue = vm->pop();
        auto name = vm->valueToElement(nameValue);
        vm->releaseAndDelete(nameValue);

        if (not name.isLitteral())
            return vm->raiseError("Global variable name must be a litteral.");

        const uint32_t slot = vm->globalSlot(name.toString());
        // The script the guard runs in: its own top level, or an imported module's
        const ObjFunction* script = vm->currentFrame->closure->function;
        const bool missing = not vm->isKeptConst(slot, script);

        if (missing)
            vm->keepConst(slot, script);

        vm->push(BOOL_VAL(missing));
        return &instr + 1;
    }

    const DecodedInstruction* op_define_global_non_popping_decoded(VM* vm, const DecodedInstruction& instr)
    {
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.size() < 2)
        {
            vm->runtimeError("Not enough values on stack for variable definition.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        auto nameValue = vm->pop();
        auto name = vm->valueToElement(nameValue);
        auto value = vm->peek();

        if (not name.isLitteral())
        {
            vm->releaseAndDelete(nameValue);
            return vm->raiseError("Global variable name must be a litteral.");
        }

        vm->defineGlobal(name.toString(), vm->retainValue(value));
        vm->releaseAndDelete(nameValue);
        return &instr + 1;
    }

    // One-byte-operand ops: operand was reading via *ip++ before; now it's
    // pre-extracted on instr.operands.byte.

    const DecodedInstruction* op_pop_n_decoded(VM* vm, const DecodedInstruction& instr)
    {
        uint8_t count = instr.operands.byte;

        for (int i = 0; i < count; i++)
        {
            auto value = vm->pop();
            if (requiresRefCount(value))
            {
                vm->releaseAndDelete(value);
            }
        }
        return &instr + 1;
    }

    const DecodedInstruction* op_get_upvalue_decoded(VM* vm, const DecodedInstruction& instr)
    {
        uint8_t slot = instr.operands.byte;

        if (slot >= vm->currentFrame->closure->function->upvalueCount)
        {
            vm->runtimeError("Upvalue index out of bounds.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }

        ObjUpvalue* upvalue = vm->currentFrame->closure->upvalues[slot];

        vm->push(vm->retainValue(*upvalue->location));
        return &instr + 1;
    }

    const DecodedInstruction* op_set_upvalue_decoded(VM* vm, const DecodedInstruction& instr)
    {
        uint8_t slot = instr.operands.byte;
#ifdef DEBUG_CHECK_STACK
        if (vm->stack.empty())
        {
            vm->runtimeError("Not enough values on stack for upvalue assignment.");
            vm->vm_return(InterpretResult::RUNTIME_ERROR);
            return nullptr;
        }
#endif
        // Through location: the local on the stack while its function runs, closed after that
        ObjUpvalue* upvalue = vm->currentFrame->closure->upvalues[slot];

        Value oldValue = *upvalue->location;

        *upvalue->location = vm->retainValue(vm->peek(0));

        if (requiresRefCount(oldValue))
        {
            vm->releaseAndDelete(oldValue);
        }
        return &instr + 1;
    }

    const DecodedInstruction* op_get_constant_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Slot pre-resolved at decode time — a single cell index, no string work.
        auto& cell = vm->globalCells[instr.operands.dword];
        if (IS_UNDEFINED(cell))
            return vm->raiseUndefinedGlobal(instr.operands.dword);

        vm->push(vm->retainValue(cell));
        return &instr + 1;
    }

    // Two-byte-operand op: operands.indexed.byte1/byte2 hold the two
    // constant indices the legacy version read via two *ip++ reads.

    const DecodedInstruction* op_set_constant_global_decoded(VM* vm, const DecodedInstruction& instr)
    {
        // Slot pre-resolved at decode time; the constant value to store is in
        // constantPtr. No name lookup at runtime.
        auto& cell = vm->globalCells[instr.operands.dword];
        if (IS_UNDEFINED(cell))
            return vm->raiseUndefinedGlobal(instr.operands.dword);

        vm->releaseAndDelete(cell);
        cell = vm->retainValue(*instr.constantPtr);
        vm->push(vm->retainValue(*instr.constantPtr));
        return &instr + 1;
    }
}