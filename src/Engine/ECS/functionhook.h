#pragma once

#include <memory>
#include <optional>
#include <queue>
#include <string>
#include <vector>

#include "Compiler/value_nanbox.h"

namespace pg
{
    struct VM;
    class EntitySystem;
    class StandardSystemImpl;
    class Statement;

    /**
     * @brief A script function given as a system's handler, found by where it starts in its file
     *
     * The function does not run in the VM that declared it: a hook program is made from its file (the
     * file's top-level imports, functions, classes and consts, then a call of the function) and runs in
     * the system's hook VM, isolated as a hook file is.
     */
    struct FunctionHookRef
    {
        /** @brief The declaring file, as it was compiled */
        std::string file;

        int line = 0;
        int column = 0;

        /** @brief The declared name, "" for an anonymous function */
        std::string name;

        /** @brief The program that was running when the handler was given: its folder is where imports are found */
        std::string program;
    };

    /**
     * @brief The reference of a handler function, or nullopt and the reason in `error`
     *
     * Refused: a value that is not a function, a function that captures a local of the function around it,
     * a function not compiled from a .pg file by the AST front end.
     */
    std::optional<FunctionHookRef> functionHookRef(VM* vm, Value value, std::string& error);

    /** @brief The registry key of a handler function: "<file>#<line>:<column>" */
    std::string functionHookKey(const FunctionHookRef& ref);

    /**
     * @brief Turn the parsed declaring file into the hook program of the handler `ref` (an AST transform)
     *
     * Keeps the top-level imports, functions, classes and consts, drops every other top-level statement,
     * and appends a call of the handler. Refuses (false, `error`) a handler that uses a top-level variable
     * of the file it does not declare itself.
     */
    bool buildHookProgram(std::queue<std::shared_ptr<Statement>>& statements, const FunctionHookRef& ref, std::string& error);

    /**
     * @brief Turn a module a hook program imports into its declarations (an AST transform)
     *
     * Keeps the top-level imports, functions, classes, consts and variables (a module's functions may use its
     * variables), drops every other top-level statement: what a module does when it is imported is for the
     * run, not for each call of a handler.
     */
    bool keepModuleDeclarations(std::queue<std::shared_ptr<Statement>>& statements, std::string& error);

    /**
     * @brief Turn a program's main file into its system declarations (an AST transform, for a reload)
     *
     * Keeps the top-level imports, functions and classes, the variables whose value calls nothing, and every
     * top-level statement that calls createSystem or onCollision or reads a variable holding a builder
     * (`var s = createSystem("A")` makes `s` one). Drops the rest: asset loads, entities, trees.
     */
    bool keepSystemDeclarations(std::queue<std::shared_ptr<Statement>>& statements, std::string& error);

    /**
     * @brief The hook program of `ref` compiled from `source`, the declaring file's text, into `out`
     *
     * Compiled as a system compiles it when its handler is given: ecs->setupVm, a `sys` module for `sysCtx`
     * (nullptr: a module with no system behind it, for a compile only), the file's imports found from the
     * folder of ref.program. "" when it compiled, otherwise why not (buildHookProgram's refusal included).
     * With `compiled`, the compile's typed natives and their outcomes are appended to its typedNatives and
     * nativeOutcomes (columba --export-web gathers every native it compiles). With `refused`, whether a failure
     * is buildHookProgram's refusal (the function cannot be a handler) rather than a compile error.
     */
    std::string compileHandlerProgram(EntitySystem* ecs, const FunctionHookRef& ref, const std::string& source,
                                      StandardSystemImpl* sysCtx, std::vector<char>& out, VM* compiled = nullptr,
                                      bool* refused = nullptr);

    /**
     * @brief Every function of a parsed file that can be given as a handler
     *
     * Each anonymous function, and each declared function whose name is read other than as the callee of a
     * call (passed, stored, returned): one only ever called is never a handler. ref.file is `file`,
     * ref.program is `program`, the line, column and name are the ones functionHookRef gives at run time.
     */
    std::vector<FunctionHookRef> handlerCandidates(const std::queue<std::shared_ptr<Statement>>& statements,
                                                   const std::string& file, const std::string& program);

    /**
     * @brief Where a precompiled hook program of `ref` is looked for: "<file>.handlers/<line>_<column>.pgc"
     *
     * The file's path made lexically normal ("hooks/../lib.pg" is "lib.pg"), as the export writes it.
     */
    std::string precompiledHandlerPath(const FunctionHookRef& ref);
}
