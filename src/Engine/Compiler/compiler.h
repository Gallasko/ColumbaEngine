#pragma once

#include "Interpreter/token.h"
#include "Interpreter/typespec.h"

#include "chunk.h"

#include "object.h"

#include "cparser.h"

#include <iostream>
#include <iomanip>
#include <queue>

namespace pg
{
    struct Local
    {
        Token name;
        int depth;
        bool isCaptured = false;
        TypeSpecPtr type = nullptr;  // `name: type`: what is assigned to it converts to it
    };

    struct Upvalue
    {
        uint8_t index;
        bool isLocal;
        TypeSpecPtr type = nullptr;  // The captured local's
    };

    struct LoopContext
    {
        int loopStart;                    // Offset for continue (future use)
        std::vector<int> breakJumps;      // Patch points for break statements
        int scopeDepth;                   // Scope depth at loop entry
        bool continuesForward = false;    // Continue is ahead of the body (a for's increment), not at loopStart
        std::vector<int> continueJumps;   // Patch points for continue statements, when it is ahead
    };

    struct VM;

    struct Compiler
    {
        VM *vm;

        Compiler(VM *vm) : vm(vm), parser(vm) {}

        // Local slots are one byte, from the first parameter on: 256 parameters and locals (a method's slot 0 is `this`)
        static constexpr int kMaxLocals = 256;

        ~Compiler();

        Value compile(std::queue<Token> tokens);

        void printTokens(std::queue<Token> tokens);

        void beginScope();
        void endScope();

        void addLocal(const Token& name);
        int findLocal(const std::string& name);
        int resolveLocal(const Token& name);

        int addUpvalue(int index, bool isLocal, TypeSpecPtr type = nullptr);
        int findUpvalue(const std::string& name);
        int resolveUpvalue(const Token& name);

        void markInitialized();

        void reset();

        Chunk& getCurrentChunk();

        // New methods for nested compiler support
        void initCompiler(FunctionType type, const std::string& name = "<script>");
        Value endCompiler();

        // Script index tracking for imports
        static int scriptIndex;

        CParser parser;

        // Modified to support nested compilers
        Compiler* enclosing = nullptr;  // Points to parent compiler
        Value currentFunction = 0x0;
        FunctionType currentType = FunctionType::TYPE_SCRIPT;

        std::vector<Local> locals;
        std::vector<LoopContext> loopContexts;  // Stack of nested loop contexts

        int localCount = 0;
        int scopeDepth = 0;

        Upvalue upvalues[UINT8_MAX];

        // Static member for tracking current compiler in the stack
        static Compiler* current;

        struct ClassCompiler { ClassCompiler* enclosing = nullptr;  };

        ClassCompiler* currentClass = nullptr;
    };
}