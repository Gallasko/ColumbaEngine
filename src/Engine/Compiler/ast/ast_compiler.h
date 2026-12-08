#pragma once

/**
 * @file ast_compiler.h
 * @brief AST -> bytecode front-end for PgScript.
 *
 * Second compiler front-end: where the Pratt front-end (CParser) emits
 * bytecode in a single pass over the token stream, this one first builds the
 * AST (Interpreter/parser.h) and then walks it as a Visitor, emitting into
 * the exact same Chunk/ObjFunction representation. Having the AST available
 * is what allows whole-program optimization passes (entity-loop and
 * component-access lowering) to run before emission.
 *
 * Emission reuses the existing machinery wholesale:
 * - The Compiler struct provides scopes, locals, upvalues, loop contexts and
 *   the nested-compiler chain (Compiler::current).
 * - The root Compiler's embedded CParser is used purely as the emission
 *   backend (writeByte/writeConstant/emitJump/patchJump/emitLoop/emitReturn
 *   and parseImportFile); it never consumes tokens on this path. All those
 *   helpers emit through the static Compiler::current, so nested function
 *   compilation works exactly like on the Pratt path.
 *
 * The bytecode produced must stay semantically identical to CParser output;
 * the differential testbench compares both front-ends over the script corpus.
 */

#include "Interpreter/visitor.h"
#include "Interpreter/token.h"

#include "../compiler.h"

#include <queue>
#include <set>
#include <vector>

namespace pg
{
    struct VM;

    class AstCompiler : public Visitor
    {
    public:
        AstCompiler(VM* vm) : vm(vm), root(vm) {}

        /**
         * Full front-end entry point: tokens -> AST -> bytecode.
         *
         * Returns the top-level script function Value, or 0x0 on error.
         */
        Value compile(std::queue<Token> tokens);

        /** Emit bytecode from an already parsed AST */
        Value compileAst(std::queue<StatementPtr> statements);

        bool hasError() const { return hadError or root.parser.hasError(); }

        /** Compiled function values owned by this front-end (root script + nested functions/imports) */
        std::vector<Value>& allocatedFunctions() { return root.parser.allocatedFunction; }

        // Expressions
        virtual void visit(BinaryExpression* expr) override;
        virtual void visit(LogicExpression* expr) override;
        virtual void visit(UnaryExpression* expr) override;
        virtual void visit(PreFixExpression* expr) override;
        virtual void visit(PostFixExpression* expr) override;
        virtual void visit(CompoundAtom* expr) override;
        virtual void visit(Atom* expr) override;
        virtual void visit(NoneAtom* expr) override;
        virtual void visit(List* expr) override;
        virtual void visit(This* expr) override;
        virtual void visit(Var* expr) override;
        virtual void visit(Assign* expr) override;
        virtual void visit(CallExpression* expr) override;
        virtual void visit(Get* expr) override;
        virtual void visit(Set* expr) override;
        virtual void visit(AnonymousFunction* expr) override;
        virtual void visit(IndexGet* expr) override;
        virtual void visit(IndexSet* expr) override;

        // Statements
        virtual void visitStatement(ExpressionStatement* stmt) override;
        virtual void visitStatement(VariableStatement* stmt) override;
        virtual void visitStatement(FunctionStatement* stmt) override;

        /** A native fun with a typed AST: its name and hash after its closure, then OP_Native_Or_Closure, so
            its define takes the C++ registered for them when there is one (aot/registry.h) */
        void emitNativeSwap(FunctionStatement* stmt);
        virtual void visitStatement(ClassStatement* stmt) override;
        virtual void visitStatement(BlockStatement* stmt) override;
        virtual void visitStatement(IfStatement* stmt) override;
        virtual void visitStatement(WhileStatement* stmt) override;
        virtual void visitStatement(ReturnStatement* stmt) override;
        virtual void visitStatement(ImportStatement* stmt) override;
        virtual void visitStatement(ForStatement* stmt) override;
        virtual void visitStatement(ForInStatement* stmt) override;
        virtual void visitStatement(BreakStatement* stmt) override;
        virtual void visitStatement(ContinueStatement* stmt) override;
        virtual void visitStatement(DPrintStatement* stmt) override;

    private:
        /** Set the line reported for subsequently emitted bytecode */
        void setLine(const Token& token) { root.parser.previousToken = token; }

        void error(const Token& token, const std::string& message);

        /**
         * Intern a property/method name into the current chunk's
         * constantStrings, mirroring the Pratt front-end's dot() helper.
         * Returns -1 on overflow (and reports the error).
         */
        int internString(const std::string& name, const Token& token);

        void writeBinaryOperator(const Token& op);

        // A field or index write. A field's leaves the value written, or with `leaveRead` the value
        // it read (`t.n++`, Set::postfix; off where nothing reads it). An index's: compileIndexSet
        // leaves the table (OP_Set_Index), for a write nobody reads, the others the value
        void compileSet(Set* expr, bool leaveRead);
        void compileSetLeavingRead(Set* expr);
        void compileIndexSet(IndexSet* expr);
        void compileIndexSetLeavingWritten(IndexSet* expr);
        void compileIndexSetLeavingRead(IndexSet* expr);

        // An expression whose value is popped unread
        void compileUnread(const ExprPtr& expr);

        // True when `stmt` is `__push(v, x)` as ListMethodsPass wrote it (CallExpression::listMethod), with v a
        // local of the function being compiled that neither x
        // assigns nor any closure inside the function names; slot is v's. The statement is then x and
        // OP_List_Push: v is read after x, not before, which only these could tell apart
        bool listPushTarget(const ExpressionStatement* stmt, int& slot);

        // The body of each function being compiled, innermost last (the script's statements first), and
        // the names its closures read, assign or step: read at its first push statement, once
        struct FunctionBody
        {
            std::vector<StatementPtr> statements;
            bool read = false;
            std::set<std::string> namedByClosures;
        };

        std::vector<FunctionBody> functionBodies;

        // The names the closures inside the function being compiled name (FunctionBody::namedByClosures)
        const std::set<std::string>& namedByClosures();

        /** Emit a value read/write for a named variable (local/upvalue/global) */
        void emitVariableGet(const Token& name);

        /**
         * Compile a nested function (named, method or anonymous) exactly like
         * CParser::parseFunction: nested Compiler, params as locals, body,
         * OP_Closure + upvalue operands.
         */
        void compileFunction(FunctionType type, const std::string& name, std::queue<ExprPtr> parameters, StatementPtr body, const Token& token,
                             const std::vector<TypeSpecPtr>& parameterTypes = {}, TypeSpecPtr returnType = nullptr);

        /** A specifier's conversion of the value on top of the stack (OP_Convert) */
        void emitConvert(const TypeSpecPtr& type, const Token& at);

        /** The value on top of the stack, about to enter `name: type`, checked against every other local of the
            function in scope that could be the same list or table under another type (OP_Check_Distinct) */
        void emitDistinctChecks(const TypeSpecPtr& type, const std::string& name, int exceptSlot, const Token& at);

        /** The types of the top-level `var`s and `const`s of the file compiled: an assignment to one of
            them converts, wherever it is in the file */
        std::unordered_map<std::string, TypeSpecPtr> globalTypes;

        /** The return type of each function being compiled, innermost last (nullptr for one without) */
        std::vector<TypeSpecPtr> returnTypes;

        /** Emit the entry cleanup shared by break/continue (pop locals deeper than the loop) */
        void emitLoopScopeUnwind();

        /** Emit each clause of an `and` chain with a popping jump of its own, added to falseJumps; an
            `or` jumps over the rest of itself on the first operand true */
        void emitAndClauses(const ExprPtr& condition, std::vector<int>& falseJumps);

        VM* vm;

        /** Root compiler for the top-level script; its parser is the emission backend */
        Compiler root;

        bool hadError = false;
    };
}
