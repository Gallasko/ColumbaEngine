#include "stdafx.h"

#include "ast_compiler.h"

#include "../vm.h"
#include "../chunk.h"

#include "ast_pass.h"
#include "pass/ast_analysis.h"

#include "Interpreter/parser.h"

#include "logger.h"

#include <functional>

// Every emission sequence in this file mirrors a case of the Pratt front-end
// (cparser.cpp) and must produce semantically identical bytecode; when
// changing anything here, check the corresponding CParser emitter first and
// keep the differential testbench green.

namespace pg
{
    namespace
    {
        const char* DOM = "AstCompiler";

        bool isAnd(const ExprPtr& e)
        {
            return e->kind() == AstKind::LogicExpression
                and std::static_pointer_cast<LogicExpression>(e)->op.type == TokenType::LOGICAND;
        }

        bool isOr(const ExprPtr& e)
        {
            return e->kind() == AstKind::LogicExpression
                and std::static_pointer_cast<LogicExpression>(e)->op.type == TokenType::LOGICOR;
        }

        // The operands of an `or` chain, left first: `a or b or c` is false only when each is
        void disjunctsOf(const ExprPtr& e, std::vector<ExprPtr>& out)
        {
            if (not isOr(e))
            {
                out.push_back(e);
                return;
            }

            auto logic = std::static_pointer_cast<LogicExpression>(e);

            disjunctsOf(logic->leftExpr, out);
            disjunctsOf(logic->rightExpr, out);
        }
    }

    Value AstCompiler::compile(std::queue<Token> tokens)
    {
        struct Depth
        {
            VM* vm;
            explicit Depth(VM* vm) : vm(vm) { ++vm->astCompileDepth; }
            ~Depth() { --vm->astCompileDepth; }
        } depth(vm);

        Parser parser(tokens);

        auto statements = parser.parse();

        if (parser.hasError())
        {
            LOG_SCRIPT_ERROR(DOM, "AST parsing failed, aborting compilation");
            hadError = true;
            return 0x0;
        }

        // The host's transforms: one for the program it asked for, one for the modules that program imports
        const auto& transform = vm->astCompileDepth == 1 ? vm->astTransform : vm->astModuleTransform;

        if (transform)
        {
            std::string transformError;

            if (not transform(statements, transformError))
            {
                LOG_SCRIPT_ERROR(DOM, transformError);
                hadError = true;
                return 0x0;
            }
        }

        // AST optimization passes: structure-level transformations only this
        // front-end can do (loop-invariant hoisting; later entity-loop and
        // component-access lowering). O0 / --no-opt disables them together
        // with the bytecode passes, but for those a program's meaning needs.
        vm->astPassManager->runAllPasses(vm, statements, vm->enableOptimizations);

        for (const auto& refused : vm->astPassManager->takeErrors())
        {
            LOG_SCRIPT_ERROR(DOM, refused);
            hadError = true;
        }

        if (hadError)
            return 0x0;

        return compileAst(std::move(statements));
    }

    Value AstCompiler::compileAst(std::queue<StatementPtr> statements)
    {
        root.initCompiler(FunctionType::TYPE_SCRIPT);
        root.parser.setCompiler(&root);

        // The script's own statements: what its push statements look for closures in
        functionBodies.clear();
        functionBodies.push_back({ast::listOf(statements)});

        // A typed top-level var converts what any statement of the file assigns to it, even one in a
        // function written above it
        globalTypes.clear();

        for (auto scan = statements; not scan.empty(); scan.pop())
        {
            const auto& stmt = scan.front();

            if (stmt and stmt->kind() == AstKind::VariableStatement)
            {
                auto var = std::static_pointer_cast<VariableStatement>(stmt);

                if (var->type)
                    globalTypes[var->name.text] = var->type;
            }
        }

        try
        {
            while (not statements.empty() and not hasError())
            {
                auto stmt = statements.front();
                statements.pop();

                if (stmt)
                    stmt->accept(this);
            }
        }
        catch (const std::exception& e)
        {
            LOG_SCRIPT_ERROR(DOM, "Exception during bytecode emission: " << e.what());
            hadError = true;
        }

        if (hasError())
        {
            // Same cleanup as Compiler::compile: never leave the static
            // compiler chain pointing at a soon-destroyed compiler
            Compiler::current = root.enclosing;
            return 0x0;
        }

        auto func = root.endCompiler();

        root.parser.allocatedFunction.push_back(func);

        return func;
    }

    void AstCompiler::error(const Token& token, const std::string& message)
    {
        hadError = true;
        root.parser.errorAt(token, message);
    }

    int AstCompiler::internString(const std::string& name, const Token& token)
    {
        auto& chunk = Compiler::current->getCurrentChunk();

        for (size_t i = 0; i < chunk.constantStrings.size(); i++)
        {
            if (chunk.constantStrings[i] == name)
                return static_cast<int>(i);
        }

        if (chunk.constantStrings.size() > kMaxLongOperand)
        {
            error(token, "Too many constant strings in chunk.");
            return -1;
        }

        chunk.constantStrings.push_back(name);

        return static_cast<int>(chunk.constantStrings.size() - 1);
    }

    void AstCompiler::emitVariableGet(const Token& name)
    {
        int arg = Compiler::current->resolveLocal(name);

        if (arg != -1)
        {
            root.parser.writeByte(OpCode::OP_Get_Local);
            root.parser.writeByte(static_cast<uint8_t>(arg));
        }
        else if ((arg = Compiler::current->resolveUpvalue(name)) != -1)
        {
            root.parser.writeByte(OpCode::OP_Get_Upvalue);
            root.parser.writeByte(static_cast<uint8_t>(arg));
        }
        else
        {
            root.parser.writeConstant(name.text);
            root.parser.writeByte(OpCode::OP_Get_Global);
        }
    }

    void AstCompiler::compileFunction(FunctionType type, const std::string& name, std::queue<ExprPtr> parameters, StatementPtr body, const Token& token,
                                      const std::vector<TypeSpecPtr>& parameterTypes, TypeSpecPtr returnType)
    {
        Compiler compiler(vm);

        compiler.initCompiler(type, name);
        compiler.beginScope();

        {
            auto function = vm->asFunction(Compiler::current->currentFunction);
            function->sourceLine = static_cast<int>(token.line);
            function->sourceColumn = static_cast<int>(token.column);
        }

        setLine(token);

        // The specified parameters, converted on entry in order once they are all locals
        struct TypedParameter { int slot; Token name; TypeSpecPtr type; };
        std::vector<TypedParameter> typedParameters;
        size_t parameterIndex = 0;

        while (not parameters.empty())
        {
            auto param = parameters.front();
            parameters.pop();

            const TypeSpecPtr parameterType = parameterIndex < parameterTypes.size() ? parameterTypes[parameterIndex] : nullptr;
            ++parameterIndex;

            auto function = vm->asFunction(Compiler::current->currentFunction);
            function->arity++;

            if (function->arity > 255)
                error(token, "Can't have more than 255 parameters.");

            if (param->kind() != AstKind::Var)
            {
                error(token, "Invalid parameter in function declaration.");
                continue;
            }

            Token varName = std::static_pointer_cast<Var>(param)->name;

            Compiler::current->addLocal(varName);
            Compiler::current->markInitialized();

            if (parameterType)
                typedParameters.push_back({Compiler::current->localCount - 1, varName, parameterType});
        }

        // Each one converted where it stands, after the checks against the parameters before it: one
        // list cannot enter as two types
        for (const auto& parameter : typedParameters)
        {
            setLine(parameter.name);
            root.parser.writeByte(OpCode::OP_Get_Local);
            root.parser.writeByte(static_cast<uint8_t>(parameter.slot));

            // Typed from here: the checks of the parameters after it see it, not the other way round
            emitDistinctChecks(parameter.type, parameter.name.text, parameter.slot, parameter.name);
            emitConvert(parameter.type, parameter.name);
            Compiler::current->locals[parameter.slot].type = parameter.type;

            root.parser.writeByte(OpCode::OP_Set_Local);
            root.parser.writeByte(static_cast<uint8_t>(parameter.slot));
            root.parser.writeByte(OpCode::OP_Pop);
        }

        // An initializer returns its instance whatever it says
        if (type == FunctionType::TYPE_INITIALIZER)
            returnType = nullptr;

        returnTypes.push_back(returnType);
        functionBodies.push_back({{body}});

        if (body)
        {
            if (body->kind() == AstKind::BlockStatement)
            {
                // Mirror CParser::parseFunction: the body block shares the
                // function scope opened above (no extra begin/endScope and no
                // OP_Pop cleanup - OP_Return unwinds the whole frame)
                auto block = std::static_pointer_cast<BlockStatement>(body);
                auto statements = block->statements;

                while (not statements.empty())
                {
                    statements.front()->accept(this);
                    statements.pop();
                }
            }
            else
            {
                // Single-statement body (only producible by the AST parser)
                body->accept(this);
            }
        }

        // Falling off the end returns none, which its return type converts like any other
        if (returnType)
        {
            setLine(token);
            root.parser.writeByte(OpCode::OP_None);
            emitConvert(returnType, token);
            root.parser.writeByte(OpCode::OP_Return);
        }

        returnTypes.pop_back();
        functionBodies.pop_back();

        auto function = compiler.endCompiler();

        root.parser.allocatedFunction.push_back(function);

        setLine(token);
        root.parser.writeIndexed(OpCode::OP_Closure, OpCode::OP_Long_Closure, Compiler::current->getCurrentChunk().addConstantIndex(function));

        for (int i = 0; i < vm->asFunction(function)->upvalueCount; i++)
        {
            root.parser.writeByte(compiler.upvalues[i].isLocal ? 1 : 0);
            root.parser.writeByte(compiler.upvalues[i].index);
        }
    }

    void AstCompiler::emitLoopScopeUnwind()
    {
        LoopContext& loop = Compiler::current->loopContexts.back();

        for (int i = Compiler::current->localCount - 1; i >= 0 and Compiler::current->locals[i].depth > loop.scopeDepth; i--)
        {
            if (Compiler::current->locals[i].isCaptured)
                root.parser.writeByte(OpCode::OP_Close_Upvalue);
            else
                root.parser.writeByte(OpCode::OP_Pop);
        }
    }

    // ------------------------------------------------------------------
    // Expressions
    // ------------------------------------------------------------------

    // Whether evaluating an expression twice is evaluating it once: no call, nothing it sets, no read
    // a __get could answer. What is not goes through OP_Peek in a `+=`, at every level
    static bool sameReadTwice(const ExprPtr& e)
    {
        switch (e->kind())
        {
            case AstKind::Var:
            case AstKind::Atom:
            case AstKind::NoneAtom:
            case AstKind::This:
                return true;

            case AstKind::CompoundAtom:
                return sameReadTwice(std::static_pointer_cast<CompoundAtom>(e)->expr);

            case AstKind::UnaryExpression:
                return sameReadTwice(std::static_pointer_cast<UnaryExpression>(e)->expr);

            case AstKind::BinaryExpression:
            {
                auto b = std::static_pointer_cast<BinaryExpression>(e);
                return sameReadTwice(b->leftExpr) and sameReadTwice(b->rightExpr);
            }

            default:
                return false;
        }
    }

    void AstCompiler::visit(BinaryExpression* expr)
    {
        expr->leftExpr->accept(this);
        expr->rightExpr->accept(this);

        writeBinaryOperator(expr->op);
    }

    void AstCompiler::writeBinaryOperator(const Token& op)
    {
        setLine(op);

        switch (op.type)
        {
            case TokenType::PLUS:
                root.parser.writeByte(OpCode::OP_Add);
                break;

            case TokenType::MINUS:
                root.parser.writeByte(OpCode::OP_Subtract);
                break;

            case TokenType::STAR:
                root.parser.writeByte(OpCode::OP_Multiply);
                break;

            case TokenType::SLASH:
                root.parser.writeByte(OpCode::OP_Divide);
                break;

            case TokenType::MOD:
                root.parser.writeByte(OpCode::OP_Modulo);
                break;

            case TokenType::EQUALEQUAL:
                root.parser.writeByte(OpCode::OP_Equal);
                break;

            case TokenType::NOTEQUAL:
                root.parser.writeByte(OpCode::OP_NotEqual);
                break;

            case TokenType::INF:
                root.parser.writeByte(OpCode::OP_Less);
                break;

            case TokenType::INFEQUAL:
                root.parser.writeByte(OpCode::OP_LessEqual);
                break;

            case TokenType::SUP:
                root.parser.writeByte(OpCode::OP_Greater);
                break;

            case TokenType::SUPEQUAL:
                root.parser.writeByte(OpCode::OP_GreaterEqual);
                break;

            default:
                error(op, "Unknown binary operator '" + op.text + "'.");
                break;
        }
    }

    void AstCompiler::visit(LogicExpression* expr)
    {
        expr->leftExpr->accept(this);

        setLine(expr->op);

        if (expr->op.type == TokenType::LOGICAND)
        {
            // Mirror andOp: short-circuit when the left operand is false
            int endJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);

            root.parser.writeByte(OpCode::OP_Pop);
            expr->rightExpr->accept(this);

            root.parser.patchJump(endJump);
        }
        else if (expr->op.type == TokenType::LOGICOR)
        {
            // Mirror orOp: short-circuit when the left operand is true
            int elseJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
            int endJump = root.parser.emitJump(OpCode::OP_Long_Jump);

            root.parser.patchJump(elseJump);
            root.parser.writeByte(OpCode::OP_Pop);

            expr->rightExpr->accept(this);
            root.parser.patchJump(endJump);
        }
        else
        {
            error(expr->op, "Unknown logic operator '" + expr->op.text + "'.");
        }
    }

    void AstCompiler::visit(UnaryExpression* expr)
    {
        expr->expr->accept(this);

        setLine(expr->op);

        switch (expr->op.type)
        {
            case TokenType::MINUS:
                root.parser.writeByte(OpCode::OP_Negate);
                break;

            case TokenType::NOT:
                root.parser.writeByte(OpCode::OP_Not);
                break;

            default:
                error(expr->op, "Unknown unary operator '" + expr->op.text + "'.");
                break;
        }
    }

    void AstCompiler::visit(PreFixExpression* expr)
    {
        // Mirror incrementOp/decrementOp: prefix ++/-- only supports plain
        // variables (locals resolve to a slot, everything else goes global by
        // name, matching the Pratt front-end which has no upvalue path here)
        setLine(expr->op);

        if (expr->expr->kind() != AstKind::Var)
        {
            error(expr->op, "Expected variable after prefix operator.");
            return;
        }

        Token varToken = std::static_pointer_cast<Var>(expr->expr)->name;

        int arg = Compiler::current->resolveLocal(varToken);

        OpCode op;
        ElementType identifier;

        if (arg != -1)
        {
            op = expr->op.type == TokenType::INCREMENT ? OpCode::OP_Incr_Local : OpCode::OP_Decr_Local;
            identifier = ElementType(arg);
        }
        else
        {
            op = expr->op.type == TokenType::INCREMENT ? OpCode::OP_Incr_Global : OpCode::OP_Decr_Global;
            identifier = ElementType(varToken.text);
        }

        root.parser.writeConstant(identifier);
        root.parser.writeByte(op);
    }

    void AstCompiler::visit(PostFixExpression* expr)
    {
        // Mirror the postfix ++/-- handling inside variable(): push the old
        // value, then emit the post-increment op with the identifier operand
        setLine(expr->op);

        if (expr->expr->kind() != AstKind::Var)
        {
            error(expr->op, "Expected variable before postfix operator.");
            return;
        }

        Token varToken = std::static_pointer_cast<Var>(expr->expr)->name;

        const bool increment = expr->op.type == TokenType::INCREMENT;

        int arg = Compiler::current->resolveLocal(varToken);

        if (arg != -1)
        {
            root.parser.writeByte(OpCode::OP_Get_Local);
            root.parser.writeByte(static_cast<uint8_t>(arg));
            root.parser.writeConstant(ElementType(arg));
            root.parser.writeByte(increment ? OpCode::OP_Post_Incr_Local : OpCode::OP_Post_Decr_Local);
        }
        else if ((arg = Compiler::current->resolveUpvalue(varToken)) != -1)
        {
            root.parser.writeUpvaluePostfix(static_cast<uint8_t>(arg), increment);
        }
        else
        {
            root.parser.writeConstant(varToken.text);
            root.parser.writeByte(OpCode::OP_Get_Global);
            root.parser.writeConstant(varToken.text);
            root.parser.writeByte(increment ? OpCode::OP_Post_Incr_Global : OpCode::OP_Post_Decr_Global);
        }
    }

    void AstCompiler::visit(CompoundAtom* expr)
    {
        expr->expr->accept(this);
    }

    void AstCompiler::visit(Atom* expr)
    {
        if (expr->value.type == UnionType::BOOL)
            root.parser.writeByte(expr->value.isTrue() ? OpCode::OP_True : OpCode::OP_False);
        else
            root.parser.writeConstant(expr->value);
    }

    void AstCompiler::visit(NoneAtom*)
    {
        root.parser.writeByte(OpCode::OP_None);
    }

    void AstCompiler::visit(List* expr)
    {
        // Mirror createTable/createTableBrace: for each entry push the value
        // then its key, then build. Braces or any explicit 'key:' entry make
        // it a table, otherwise it is a vector. Past 255 entries the literal
        // is built 255 entries at a time (CParser::writeLiteralBatch).
        setLine(expr->squareBracket);

        auto entries = expr->entries;

        const bool buildTable = expr->braceForm or expr->hasExplicitKeys;

        size_t count = 0;
        bool built = false;

        while (not entries.empty())
        {
            auto entry = entries.front();
            entries.pop();

            entry.value->accept(this);

            // Keys are constants: implicit indices are int Atoms, and an explicit key is an integer
            // when it is written as one (`{1: x}` is `t[1]`, not `t["1"]`), else its text (a
            // string constant), mirroring createTable on the Pratt path
            if (entry.explicitKey)
            {
                if (entry.key->kind() == AstKind::Atom and std::static_pointer_cast<Atom>(entry.key)->value.type == UnionType::INT)
                {
                    root.parser.writeConstant(std::static_pointer_cast<Atom>(entry.key)->value);
                }
                else if (entry.key->kind() == AstKind::Atom or entry.key->kind() == AstKind::Var)
                {
                    root.parser.writeConstant(entry.key->getName());
                }
                else
                {
                    error(expr->squareBracket, "Unsupported table key expression.");
                    return;
                }
            }
            else
            {
                root.parser.writeConstant(std::static_pointer_cast<Atom>(entry.key)->value);
            }

            count++;

            if (count == kLiteralBatch)
            {
                root.parser.writeLiteralBatch(buildTable, built, count);
                built = true;
                count = 0;
            }
        }

        if (count > 0 or not built)
            root.parser.writeLiteralBatch(buildTable, built, count);
    }

    void AstCompiler::visit(This* expr)
    {
        if (Compiler::current->currentClass == nullptr)
        {
            error(expr->name, "Can't use 'this' outside of a class.");
            return;
        }

        setLine(expr->name);
        emitVariableGet(expr->name);
    }

    void AstCompiler::visit(Var* expr)
    {
        setLine(expr->name);
        emitVariableGet(expr->name);
    }

    void AstCompiler::visit(Assign* expr)
    {
        setLine(expr->name);

        int arg = Compiler::current->resolveLocal(expr->name);

        OpCode setOp = OpCode::OP_Set_Local;

        if (arg == -1 and (arg = Compiler::current->resolveUpvalue(expr->name)) != -1)
            setOp = OpCode::OP_Set_Upvalue;

        if (arg != -1)
        {
            expr->expr->accept(this);

            // A specified local or captured local converts what it is given (`+=` is an assignment too)
            const TypeSpecPtr type = setOp == OpCode::OP_Set_Local ? Compiler::current->locals[arg].type : Compiler::current->upvalues[arg].type;

            if (type)
            {
                if (setOp == OpCode::OP_Set_Local)
                    emitDistinctChecks(type, expr->name.text, arg, expr->name);

                emitConvert(type, expr->name);
            }

            setLine(expr->name);
            root.parser.writeByte(setOp);
            root.parser.writeByte(static_cast<uint8_t>(arg));
        }
        else
        {
            expr->expr->accept(this);

            // A specified top-level var of this file
            const auto global = globalTypes.find(expr->name.text);

            if (global != globalTypes.end())
                emitConvert(global->second, expr->name);

            setLine(expr->name);
            root.parser.writeConstant(expr->name.text);
            root.parser.writeByte(OpCode::OP_Set_Global);
        }
    }

    void AstCompiler::visit(CallExpression* expr)
    {
        setLine(expr->paren);

        auto emitArgs = [this](std::queue<ExprPtr> args, const Token& paren) -> int
        {
            int argCount = 0;

            while (not args.empty())
            {
                if (argCount == 255)
                {
                    error(paren, "Can't have more than 255 arguments.");
                    return -1;
                }

                args.front()->accept(this);
                args.pop();
                argCount++;
            }

            return argCount;
        };

        // Method call on a property access compiles to OP_Invoke (mirror dot())
        if (expr->caller->kind() == AstKind::Get)
        {
            auto getExpr = std::static_pointer_cast<Get>(expr->caller);

            getExpr->object->accept(this);

            // Intern before emitting the arguments to keep the interning
            // order identical to the Pratt front-end
            int stringIndex = internString(getExpr->name.text, getExpr->name);

            if (stringIndex < 0)
                return;

            int argCount = emitArgs(expr->args, expr->paren);

            if (argCount < 0)
                return;

            setLine(expr->paren);
            root.parser.writeIndexed(OpCode::OP_Invoke, OpCode::OP_Long_Invoke, static_cast<size_t>(stringIndex));
            root.parser.writeByte(static_cast<uint8_t>(argCount));
        }
        else
        {
            expr->caller->accept(this);

            int argCount = emitArgs(expr->args, expr->paren);

            if (argCount < 0)
                return;

            setLine(expr->paren);
            root.parser.emitBytes(OpCode::OP_Call, static_cast<uint8_t>(argCount));
        }
    }

    void AstCompiler::visit(Get* expr)
    {
        expr->object->accept(this);

        setLine(expr->name);

        int stringIndex = internString(expr->name.text, expr->name);

        if (stringIndex < 0)
            return;

        root.parser.writeIndexed(OpCode::OP_Get_Property, OpCode::OP_Long_Get_Property, static_cast<size_t>(stringIndex));
    }

    void AstCompiler::visit(Set* expr)
    {
        compileSet(expr, expr->postfix);
    }

    void AstCompiler::compileSet(Set* expr, bool leaveRead)
    {
        if (leaveRead)
        {
            compileSetLeavingRead(expr);
            return;
        }

        expr->object->accept(this);

        setLine(expr->name);

        // Intern before the value expression, mirroring dot()
        int stringIndex = internString(expr->name.text, expr->name);

        if (stringIndex < 0)
            return;

        if (expr->compound and not sameReadTwice(expr->object))
        {
            auto value = std::static_pointer_cast<BinaryExpression>(expr->value);

            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(0);
            root.parser.writeIndexed(OpCode::OP_Get_Property, OpCode::OP_Long_Get_Property, static_cast<size_t>(stringIndex));

            value->rightExpr->accept(this);
            writeBinaryOperator(value->op);
        }
        else
            expr->value->accept(this);

        setLine(expr->name);
        root.parser.writeIndexed(OpCode::OP_Set_Property, OpCode::OP_Long_Set_Property, static_cast<size_t>(stringIndex));
    }

    // `t.n++`: the field read stays under the write, which is dropped
    void AstCompiler::compileSetLeavingRead(Set* expr)
    {
        auto value = std::static_pointer_cast<BinaryExpression>(expr->value);
        const bool twice = sameReadTwice(expr->object);

        expr->object->accept(this);

        setLine(expr->name);

        int stringIndex = internString(expr->name.text, expr->name);

        if (stringIndex < 0)
            return;

        if (twice)
        {
            // [read] [object] [read] -> [read] [written]
            root.parser.writeIndexed(OpCode::OP_Get_Property, OpCode::OP_Long_Get_Property, static_cast<size_t>(stringIndex));

            expr->object->accept(this);

            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
        }
        else
        {
            // [object] [read] [object] [read] -> [object] [read] [written]
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(0);
            root.parser.writeIndexed(OpCode::OP_Get_Property, OpCode::OP_Long_Get_Property, static_cast<size_t>(stringIndex));

            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
        }

        value->rightExpr->accept(this);
        writeBinaryOperator(value->op);

        setLine(expr->name);
        root.parser.writeIndexed(OpCode::OP_Set_Property, OpCode::OP_Long_Set_Property, static_cast<size_t>(stringIndex));
        root.parser.writeByte(OpCode::OP_Pop);

        if (not twice)
        {
            root.parser.writeByte(OpCode::OP_Drop_Under);
            root.parser.writeByte(1);
        }
    }

    void AstCompiler::visit(AnonymousFunction* expr)
    {
        // The Pratt front-end names anonymous functions after the 'fun'
        // keyword token it just consumed
        compileFunction(FunctionType::TYPE_FUNCTION, expr->token.text, expr->parameters, expr->body, expr->token);
    }

    void AstCompiler::visit(IndexGet* expr)
    {
        expr->object->accept(this);
        expr->index->accept(this);

        setLine(expr->bracket);
        root.parser.writeByte(OpCode::OP_Get_Index);
    }

    void AstCompiler::visit(IndexSet* expr)
    {
        if (expr->postfix)
            compileIndexSetLeavingRead(expr);
        else
            compileIndexSetLeavingWritten(expr);
    }

    // What OP_Set_Index leaves is the table: for a write nobody reads
    void AstCompiler::compileIndexSet(IndexSet* expr)
    {
        expr->object->accept(this);
        expr->index->accept(this);

        if (expr->compound and not (sameReadTwice(expr->object) and sameReadTwice(expr->index)))
        {
            auto value = std::static_pointer_cast<BinaryExpression>(expr->value);

            // Both stay for the write
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);

            setLine(expr->bracket);
            root.parser.writeByte(OpCode::OP_Get_Index);

            value->rightExpr->accept(this);
            writeBinaryOperator(value->op);
        }
        else
            expr->value->accept(this);

        setLine(expr->bracket);
        root.parser.writeByte(OpCode::OP_Set_Index);
    }

    // `var x = (t[k] = v)`, `++t[k]`: the value written stays under the write, which is dropped
    void AstCompiler::compileIndexSetLeavingWritten(IndexSet* expr)
    {
        expr->object->accept(this);
        expr->index->accept(this);

        if (expr->compound)
        {
            auto value = std::static_pointer_cast<BinaryExpression>(expr->value);

            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);

            setLine(expr->bracket);
            root.parser.writeByte(OpCode::OP_Get_Index);

            value->rightExpr->accept(this);
            writeBinaryOperator(value->op);
        }
        else
            expr->value->accept(this);

        // [object] [index] [written] [object] [index] [written] -> [object] [index] [written] [table]
        for (int i = 0; i < 3; ++i)
        {
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(2);
        }

        setLine(expr->bracket);
        root.parser.writeByte(OpCode::OP_Set_Index);
        root.parser.writeByte(OpCode::OP_Pop);
        root.parser.writeByte(OpCode::OP_Drop_Under);
        root.parser.writeByte(2);
    }

    // `t[k]++`: the row read stays under the write, which is dropped
    void AstCompiler::compileIndexSetLeavingRead(IndexSet* expr)
    {
        auto value = std::static_pointer_cast<BinaryExpression>(expr->value);
        const bool twice = sameReadTwice(expr->object) and sameReadTwice(expr->index);

        expr->object->accept(this);
        expr->index->accept(this);

        if (twice)
        {
            // [read] [object] [index] [read] -> [read] [table]
            setLine(expr->bracket);
            root.parser.writeByte(OpCode::OP_Get_Index);

            expr->object->accept(this);
            expr->index->accept(this);

            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(2);
        }
        else
        {
            // [object] [index] [read] [object] [index] [read] -> [object] [index] [read] [table]
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);
            root.parser.writeByte(OpCode::OP_Peek);
            root.parser.writeByte(1);

            setLine(expr->bracket);
            root.parser.writeByte(OpCode::OP_Get_Index);

            for (int i = 0; i < 3; ++i)
            {
                root.parser.writeByte(OpCode::OP_Peek);
                root.parser.writeByte(2);
            }
        }

        value->rightExpr->accept(this);
        writeBinaryOperator(value->op);

        setLine(expr->bracket);
        root.parser.writeByte(OpCode::OP_Set_Index);
        root.parser.writeByte(OpCode::OP_Pop);

        if (not twice)
        {
            root.parser.writeByte(OpCode::OP_Drop_Under);
            root.parser.writeByte(2);
        }
    }

    // ------------------------------------------------------------------
    // Statements
    // ------------------------------------------------------------------

    void AstCompiler::compileUnread(const ExprPtr& expr)
    {
        // A `t.n++` nobody reads is a `t.n += 1`
        if (expr->kind() == AstKind::Set)
            compileSet(static_cast<Set*>(expr.get()), false);
        else if (expr->kind() == AstKind::IndexSet)
            compileIndexSet(static_cast<IndexSet*>(expr.get()));
        else
            expr->accept(this);
    }

    const std::set<std::string>& AstCompiler::namedByClosures()
    {
        FunctionBody& body = functionBodies.back();

        if (body.read)
            return body.namedByClosures;

        body.read = true;

        std::set<std::string>& names = body.namedByClosures;

        // Every name read, assigned or stepped in a closure, the closures inside it included. A ++ or
        // a -- holds its variable by name alone
        const ast::ExprVisit addName = [&names](const ExprPtr& e)
        {
            const AstKind kind = e->kind();

            if (kind == AstKind::Var)
                names.insert(static_cast<const Var*>(e.get())->name.text);
            else if (kind == AstKind::Assign)
                names.insert(static_cast<const Assign*>(e.get())->name.text);
            else if (kind == AstKind::PreFixExpression or kind == AstKind::PostFixExpression)
                names.insert(ast::incrementParts(e).name->text);
        };

        // The closures of the function's own statements: its funs, its classes' methods, its lambdas
        std::function<void(const StatementPtr&)> scan = [&](const StatementPtr& statement)
        {
            ast::eachStatement(statement, [&](const StatementPtr& s)
            {
                if (s->kind() == AstKind::FunctionStatement)
                    ast::eachExpr(static_cast<const FunctionStatement*>(s.get())->body, addName, true, ast::KeptFills::Walk);
                else if (s->kind() == AstKind::ClassStatement)
                {
                    for (auto methods = static_cast<const ClassStatement*>(s.get())->methods; not methods.empty(); methods.pop())
                        ast::eachExpr(methods.front()->body, addName, true, ast::KeptFills::Walk);
                }
                else if (s->kind() == AstKind::VariableStatement)
                {
                    for (const auto& fill : static_cast<const VariableStatement*>(s.get())->keptFills)
                        scan(fill);
                }
            });

            ast::eachExpr(statement, [&](const ExprPtr& e)
            {
                if (e->kind() == AstKind::AnonymousFunction)
                    ast::eachExpr(static_cast<const AnonymousFunction*>(e.get())->body, addName, true, ast::KeptFills::Walk);
            }, false, ast::KeptFills::Walk);
        };

        for (const auto& statement : body.statements)
            scan(statement);

        return names;
    }

    bool AstCompiler::listPushTarget(const ExpressionStatement* stmt, int& slot)
    {
        if (not stmt->expr or stmt->expr->kind() != AstKind::CallExpression or functionBodies.empty())
            return false;

        const auto* call = static_cast<const CallExpression*>(stmt->expr.get());

        // Only the pushes ListMethodsPass wrote (O2 and above): a `__push(v, x)` written by hand stays the call
        if (not call->listMethod or call->args.size() != 2 or ast::varName(call->caller) != "__push")
            return false;

        // The global `__push`, which ListMethodsPass writes, not a variable of the script's
        const Token& push = static_cast<const Var*>(call->caller.get())->name;

        if (Compiler::current->resolveLocal(push) != -1 or Compiler::current->resolveUpvalue(push) != -1)
            return false;

        const ExprPtr& list = call->args.front();

        if (list->kind() != AstKind::Var)
            return false;

        const Token& listName = static_cast<const Var*>(list.get())->name;
        const int local = Compiler::current->resolveLocal(listName);

        if (local == -1)
            return false;

        // A value that assigns or steps the list would see the opcode read it after
        bool assigned = false;

        ast::eachExpr(call->args.back(), [&](const ExprPtr& e)
        {
            const AstKind kind = e->kind();

            if (kind == AstKind::Assign)
                assigned = assigned or static_cast<const Assign*>(e.get())->name.text == listName.text;
            else if (kind == AstKind::PreFixExpression or kind == AstKind::PostFixExpression)
                assigned = assigned or ast::incrementParts(e).name->text == listName.text;
        });

        // A closure could, from any call the value makes
        if (assigned or namedByClosures().count(listName.text) != 0)
            return false;

        slot = local;
        return true;
    }

    void AstCompiler::visitStatement(ExpressionStatement* stmt)
    {
        int slot = -1;

        // `v.push(x)` of a local list: x, then the append into v (OP_List_Push), which leaves nothing
        if (listPushTarget(stmt, slot))
        {
            const auto* call = static_cast<const CallExpression*>(stmt->expr.get());

            setLine(call->paren);
            call->args.back()->accept(this);

            setLine(call->paren);
            root.parser.writeByte(OpCode::OP_List_Push);
            root.parser.writeByte(static_cast<uint8_t>(slot));
            return;
        }

        compileUnread(stmt->expr);

        root.parser.writeByte(OpCode::OP_Pop);
    }

    void AstCompiler::visitStatement(VariableStatement* stmt)
    {
        setLine(stmt->name);

        if (stmt->type and stmt->isConstexpr)
        {
            error(stmt->name, "a constexpr takes no type: " + stmt->name.text);
            return;
        }

        // No value is the default 0, which only a number or `any` can take
        if (stmt->type and not stmt->expr)
        {
            const auto kind = stmt->type->kind;

            if (kind != TypeSpec::Kind::Int and kind != TypeSpec::Kind::Float and kind != TypeSpec::Kind::Any)
            {
                error(stmt->name, "a specified var needs a value: " + stmt->name.text);
                return;
            }
        }

        if (stmt->isConstexpr and Compiler::current->scopeDepth > 0)
        {
            error(stmt->name, "constexpr is for a script's top level: " + stmt->name.text);
            return;
        }

        // Nothing may compile as a constexpr unproved (a VM without ProgramConstsPass)
        if (stmt->isConstexpr and not stmt->proven)
        {
            error(stmt->name, "constexpr not proved: " + stmt->name.text);
            return;
        }

        // `const name = value` at the top of a script: the value is made on the script's first run on
        // this VM, over whatever stood in the global (a native, the host's); later runs keep it
        if (stmt->isConst and stmt->expr and Compiler::current->scopeDepth == 0)
        {
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Global_Missing);

            int keptJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

            stmt->expr->accept(this);

            if (stmt->type)
                emitConvert(stmt->type, stmt->name);

            setLine(stmt->name);
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Define_Global);

            // The constant entries set right after it, kept with it (RunOncePass)
            for (const auto& fill : stmt->keptFills)
                fill->accept(this);

            int endJump = root.parser.emitJump(OpCode::OP_Long_Jump);

            root.parser.patchJump(keptJump);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

            root.parser.patchJump(endJump);
            return;
        }

        if (Compiler::current->scopeDepth > 0)
        {
            Compiler::current->addLocal(stmt->name);
            Compiler::current->locals.back().type = stmt->type;
        }

        if (stmt->expr)
            stmt->expr->accept(this);
        else
            root.parser.writeConstant(ElementType()); // Default initialize to 0

        if (stmt->type)
        {
            if (Compiler::current->scopeDepth > 0)
                emitDistinctChecks(stmt->type, stmt->name.text, Compiler::current->localCount - 1, stmt->name);

            emitConvert(stmt->type, stmt->name);
        }

        if (Compiler::current->scopeDepth > 0)
        {
            Compiler::current->markInitialized();
            return;
        }

        setLine(stmt->name);
        root.parser.writeConstant(stmt->name.text);
        root.parser.writeByte(OpCode::OP_Define_Global);
    }

    void AstCompiler::visitStatement(FunctionStatement* stmt)
    {
        setLine(stmt->name);

        if (stmt->isNative)
        {
            if (Compiler::current->scopeDepth > 0)
            {
                error(stmt->name, "native is for a top-level fun: " + stmt->name.text);
                return;
            }

            // It can be called from anywhere: what it is given converts on entry, so it must say what
            auto parameters = stmt->parameters;

            for (size_t i = 0; not parameters.empty(); ++i, parameters.pop())
            {
                if (i >= stmt->parameterTypes.size() or not stmt->parameterTypes[i])
                {
                    const std::string parameter = parameters.front()->kind() == AstKind::Var ? std::static_pointer_cast<Var>(parameters.front())->name.text : "?";

                    error(stmt->name, "parameter '" + parameter + "' of native fun '" + stmt->name.text + "' needs a type");
                    return;
                }
            }
        }

        if (Compiler::current->scopeDepth > 0)
            Compiler::current->addLocal(stmt->name);

        Compiler::current->markInitialized();

        // A function of the program defined once and never written: made on the script's first run
        // on this VM, over whatever stood in the global (a native, the host's), kept by the later
        // runs as a `const` is (RunOncePass)
        if (stmt->keptOnce and Compiler::current->scopeDepth == 0)
        {
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Global_Missing);

            int keptJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

            compileFunction(FunctionType::TYPE_FUNCTION, stmt->name.text, stmt->parameters, stmt->body, stmt->name, stmt->parameterTypes, stmt->returnType);
            emitNativeSwap(stmt);

            setLine(stmt->name);
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Define_Global);

            int endJump = root.parser.emitJump(OpCode::OP_Long_Jump);

            root.parser.patchJump(keptJump);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

            root.parser.patchJump(endJump);
            return;
        }

        compileFunction(FunctionType::TYPE_FUNCTION, stmt->name.text, stmt->parameters, stmt->body, stmt->name, stmt->parameterTypes, stmt->returnType);

        if (Compiler::current->scopeDepth == 0)
        {
            emitNativeSwap(stmt);
            setLine(stmt->name);
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Define_Global);
        }
    }

    void AstCompiler::emitNativeSwap(FunctionStatement* stmt)
    {
        if (stmt->nativeHash.empty())
            return;

        setLine(stmt->name);
        root.parser.writeConstant(stmt->name.text);
        root.parser.writeConstant(stmt->nativeHash);
        root.parser.writeByte(OpCode::OP_Native_Or_Closure);
    }

    void AstCompiler::visitStatement(ClassStatement* stmt)
    {
        setLine(stmt->name);

        auto value = vm->createString(stmt->name.text);
        const size_t nameConstant = Compiler::current->getCurrentChunk().addConstantIndex(value);
        root.parser.writeIndexed(OpCode::OP_Class, OpCode::OP_Long_Class, nameConstant);

        if (Compiler::current->scopeDepth > 0)
        {
            Compiler::current->addLocal(stmt->name);
            Compiler::current->markInitialized();
        }
        else
        {
            root.parser.writeConstant(stmt->name.text);
            root.parser.writeByte(OpCode::OP_Define_Global);
        }

        Compiler::ClassCompiler classCompiler;
        classCompiler.enclosing = Compiler::current->currentClass;

        Compiler::current->currentClass = &classCompiler;

        root.parser.pushVariableInStack(stmt->name.text);

        auto methods = stmt->methods;

        while (not methods.empty())
        {
            auto method = methods.front();
            methods.pop();

            FunctionType type = method->name.text == "init" ?
                FunctionType::TYPE_INITIALIZER : FunctionType::TYPE_METHOD;

            compileFunction(type, method->name.text, method->parameters, method->body, method->name, method->parameterTypes, method->returnType);

            setLine(method->name);
            root.parser.writeIndexed(OpCode::OP_Method, OpCode::OP_Long_Method,
                                     Compiler::current->getCurrentChunk().addConstantIndex(vm->createString(method->name.text)));
        }

        root.parser.writeByte(OpCode::OP_Pop);

        Compiler::current->currentClass = classCompiler.enclosing;
    }

    void AstCompiler::visitStatement(BlockStatement* stmt)
    {
        Compiler::current->beginScope();

        auto statements = stmt->statements;

        while (not statements.empty())
        {
            if (statements.front())
                statements.front()->accept(this);

            statements.pop();
        }

        Compiler::current->endScope();
    }

    void AstCompiler::emitAndClauses(const ExprPtr& condition, std::vector<int>& falseJumps)
    {
        if (isAnd(condition))
        {
            auto logic = std::static_pointer_cast<LogicExpression>(condition);

            emitAndClauses(logic->leftExpr, falseJumps);
            emitAndClauses(logic->rightExpr, falseJumps);
            return;
        }

        // Each operand but the last: false tries the next, true jumps past the last. The last
        // leaves for the else as an `and` clause does
        if (isOr(condition))
        {
            std::vector<ExprPtr> disjuncts;
            disjunctsOf(condition, disjuncts);

            std::vector<int> trueJumps;

            for (size_t i = 0; i + 1 < disjuncts.size(); ++i)
            {
                std::vector<int> tryNext;
                emitAndClauses(disjuncts[i], tryNext);

                trueJumps.push_back(root.parser.emitJump(OpCode::OP_Long_Jump));

                for (int offset : tryNext)
                    root.parser.patchJump(offset);
            }

            emitAndClauses(disjuncts.back(), falseJumps);

            for (int offset : trueJumps)
                root.parser.patchJump(offset);

            return;
        }

        condition->accept(this);

        falseJumps.push_back(root.parser.emitJump(OpCode::OP_Long_Jump_If_False_Popping));
    }

    void AstCompiler::visitStatement(IfStatement* stmt)
    {
        // Nothing wants the value of an `and` or an `or` tested here: each clause leaves for the else
        // (or for the then) on its own, with no value kept on the stack to test again
        if (isAnd(stmt->condition) or isOr(stmt->condition))
        {
            std::vector<int> falseJumps;
            emitAndClauses(stmt->condition, falseJumps);

            stmt->thenBranch->accept(this);

            int endJump = -1;

            if (stmt->elseBranch)
                endJump = root.parser.emitJump(OpCode::OP_Long_Jump);

            for (int offset : falseJumps)
                root.parser.patchJump(offset);

            if (stmt->elseBranch)
            {
                stmt->elseBranch->accept(this);
                root.parser.patchJump(endJump);
            }

            return;
        }

        stmt->condition->accept(this);

        int thenJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
        root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

        stmt->thenBranch->accept(this);

        int elseJump = root.parser.emitJump(OpCode::OP_Long_Jump);

        root.parser.patchJump(thenJump);
        root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

        if (stmt->elseBranch)
            stmt->elseBranch->accept(this);

        root.parser.patchJump(elseJump);
    }

    void AstCompiler::visitStatement(WhileStatement* stmt)
    {
        int loopStart = static_cast<int>(Compiler::current->getCurrentChunk().code.size());

        Compiler::current->loopContexts.push_back({
            loopStart,
            std::vector<int>(),
            Compiler::current->scopeDepth
        });

        stmt->condition->accept(this);

        int exitJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
        root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

        stmt->body->accept(this);
        root.parser.emitLoop(loopStart);

        root.parser.patchJump(exitJump);
        root.parser.writeByte(OpCode::OP_Pop); // Pop the condition

        for (int offset : Compiler::current->loopContexts.back().breakJumps)
            root.parser.patchJump(offset);

        Compiler::current->loopContexts.pop_back();
    }

    void AstCompiler::visitStatement(ReturnStatement* stmt)
    {
        setLine(stmt->name);

        const TypeSpecPtr returnType = returnTypes.empty() ? nullptr : returnTypes.back();

        if (not stmt->value)
        {
            // A bare return gives none, which a return type converts
            if (returnType)
            {
                root.parser.writeByte(OpCode::OP_None);
                emitConvert(returnType, stmt->name);
                root.parser.writeByte(OpCode::OP_Return);
                return;
            }

            root.parser.emitReturn();
            return;
        }

        if (Compiler::current->currentType == FunctionType::TYPE_INITIALIZER)
        {
            error(stmt->name, "Can't return a value from an initializer.");
        }

        if (Compiler::current->currentType == FunctionType::TYPE_SCRIPT)
        {
            // Top-level return: discard the value and exit the script
            stmt->value->accept(this);

            setLine(stmt->name);
            root.parser.writeByte(OpCode::OP_Pop);
            root.parser.emitReturn();
        }
        else
        {
            stmt->value->accept(this);

            if (returnType)
                emitConvert(returnType, stmt->name);

            setLine(stmt->name);
            root.parser.writeByte(OpCode::OP_Return);
        }
    }

    void AstCompiler::emitConvert(const TypeSpecPtr& type, const Token& at)
    {
        const int text = internString(type->text(), at);

        if (text < 0)
            return;

        setLine(at);
        root.parser.writeIndexed(OpCode::OP_Convert, OpCode::OP_Long_Convert, static_cast<size_t>(text));
    }

    void AstCompiler::emitDistinctChecks(const TypeSpecPtr& type, const std::string& name, int exceptSlot, const Token& at)
    {
        const bool container = type->kind == TypeSpec::Kind::List or type->kind == TypeSpec::Kind::Table;

        if (not container)
            return;

        // Only the locals of this function: a list and a table are never the same value, nor two
        // types whose elements are alike
        for (int slot = 0; slot < Compiler::current->localCount; ++slot)
        {
            const Local& other = Compiler::current->locals[slot];

            if (slot == exceptSlot or not other.type or other.type->kind != type->kind or other.type->element->text() == type->element->text())
                continue;

            const std::string what = type->kind == TypeSpec::Kind::List ? "list" : "table";
            const std::string message = "the same " + what + " is '" + other.name.text + ": " + other.type->text() + "' and '" + name + ": " + type->text() + "'";

            const int text = internString(message, at);

            if (text < 0)
                return;

            setLine(at);
            // The slot, then the message's index: one byte, or three (high first) in the long form
            if (text <= 255)
            {
                root.parser.writeByte(OpCode::OP_Check_Distinct);
                root.parser.writeByte(static_cast<uint8_t>(slot));
                root.parser.writeByte(static_cast<uint8_t>(text));
            }
            else
            {
                root.parser.writeByte(OpCode::OP_Long_Check_Distinct);
                root.parser.writeByte(static_cast<uint8_t>(slot));
                root.parser.writeByte(static_cast<uint8_t>((text >> 16) & 0xFF));
                root.parser.writeByte(static_cast<uint8_t>((text >> 8) & 0xFF));
                root.parser.writeByte(static_cast<uint8_t>(text & 0xFF));
            }
        }
    }

    void AstCompiler::visitStatement(ImportStatement* stmt)
    {
        setLine(stmt->name);

        if (stmt->isNamed)
        {
            error(stmt->name, "Named imports are not supported by the bytecode front-end.");
            return;
        }

        auto imports = stmt->imports;

        // `import "module" as alias`: a native module's functions bound to a table (the parser
        // takes `as` after a single module only)
        if (stmt->importName and imports.size() == 1)
        {
            std::string moduleName = imports.front()->getName();
            if (moduleName.size() >= 2 and moduleName.front() == '"' and moduleName.back() == '"')
                moduleName = moduleName.substr(1, moduleName.size() - 2);

            const std::string alias = stmt->importName->getName();
            auto isIdentifier = [](const std::string& text) {
                if (text.empty() or std::isdigit(static_cast<unsigned char>(text[0])))
                    return false;
                for (char c : text)
                    if (not (std::isalnum(static_cast<unsigned char>(c)) or c == '_'))
                        return false;
                return true;
            };
            // A string literal names itself without its quotes: the expression must be a name
            if (stmt->importName->kind() != AstKind::Var or not isIdentifier(alias))
            {
                error(stmt->name, "`as` needs a name: import \"" + moduleName + "\" as name");
                return;
            }

            // Resolved as a plain import is, the file first: a file is refused, not shadowed
            if (root.parser.parseImportFile(moduleName))
            {
                error(stmt->name, "`as` takes a native module only for now: '" + moduleName + "' is a file");
                return;
            }

            if (not vm->loadNativeModuleAs(moduleName, alias))
            {
                error(stmt->name, "Failed to import module '" + moduleName + "': not found as file or native module");
                return;
            }

            Compiler::current->getCurrentChunk().importedModules.push_back(VM::importRecord(moduleName, alias));
            return;
        }

        while (not imports.empty())
        {
            auto import = imports.front();
            imports.pop();

            std::string moduleName = import->getName();

            // Defensively strip quotes, mirroring getModuleName()
            if (moduleName.size() >= 2 and moduleName.front() == '"' and moduleName.back() == '"')
                moduleName = moduleName.substr(1, moduleName.size() - 2);

            if (not root.parser.parseImportFile(moduleName))
            {
                if (not vm->loadNativeModule(moduleName))
                {
                    error(stmt->name, "Failed to import module '" + moduleName + "': not found as file or native module");
                }
                else
                {
                    // Track native imports for bytecode caching
                    Compiler::current->getCurrentChunk().importedModules.push_back(moduleName);
                }
            }
        }
    }

    void AstCompiler::visitStatement(ForStatement* stmt)
    {
        Compiler::current->beginScope();

        // Initializer
        if (stmt->initializer)
        {
            if (stmt->initializer->kind() == AstKind::VariableStatement)
            {
                auto varStmt = std::static_pointer_cast<VariableStatement>(stmt->initializer);

                setLine(varStmt->name);
                Compiler::current->addLocal(varStmt->name);

                if (varStmt->expr)
                    varStmt->expr->accept(this);
                else
                    root.parser.writeByte(OpCode::OP_False); // Mirror CParser's for-loop default init

                Compiler::current->markInitialized();
            }
            else
            {
                // Expression initializer (emits its own OP_Pop)
                stmt->initializer->accept(this);
            }
        }

        int loopStart = static_cast<int>(Compiler::current->getCurrentChunk().code.size());

        Compiler::current->loopContexts.push_back({
            loopStart,
            std::vector<int>(),
            Compiler::current->scopeDepth
        });

        // Condition
        int exitJump = -1;

        if (stmt->condition)
        {
            stmt->condition->accept(this);

            exitJump = root.parser.emitJump(OpCode::OP_Long_Jump_If_False);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition
        }

        // Continue must reach the increment, not the condition, and it is written after the body
        Compiler::current->loopContexts.back().continuesForward = stmt->increment != nullptr;

        // Body
        stmt->body->accept(this);

        // Increment: one back-branch for the whole loop, the shape LoopRotationPass turns into a
        // test at the bottom (the Pratt front-end threads a jump around it instead)
        if (stmt->increment)
        {
            for (int offset : Compiler::current->loopContexts.back().continueJumps)
                root.parser.patchJump(offset);

            compileUnread(stmt->increment);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the increment expression result
        }

        root.parser.emitLoop(loopStart);

        if (exitJump != -1)
        {
            root.parser.patchJump(exitJump);
            root.parser.writeByte(OpCode::OP_Pop); // Pop the condition
        }

        for (int offset : Compiler::current->loopContexts.back().breakJumps)
            root.parser.patchJump(offset);

        Compiler::current->loopContexts.pop_back();

        Compiler::current->endScope();
    }

    void AstCompiler::visitStatement(ForInStatement* stmt)
    {
        // The same loop as the Pratt front-end's: CParser::emitForIn
        Compiler::current->beginScope();

        setLine(stmt->varName);

        stmt->iterable->accept(this);
        // Stack: [iterable]

        root.parser.emitForIn(stmt->varName, [this, stmt]() { stmt->body->accept(this); });

        Compiler::current->endScope();
    }

    void AstCompiler::visitStatement(BreakStatement* stmt)
    {
        setLine(stmt->token);

        if (Compiler::current->loopContexts.empty())
        {
            error(stmt->token, "Cannot use 'break' outside of a loop.");
            return;
        }

        emitLoopScopeUnwind();

        int jumpOffset = root.parser.emitJump(OpCode::OP_Long_Jump);
        Compiler::current->loopContexts.back().breakJumps.push_back(jumpOffset);
    }

    void AstCompiler::visitStatement(ContinueStatement* stmt)
    {
        setLine(stmt->token);

        if (Compiler::current->loopContexts.empty())
        {
            error(stmt->token, "Cannot use 'continue' outside of a loop.");
            return;
        }

        emitLoopScopeUnwind();

        LoopContext& loop = Compiler::current->loopContexts.back();

        if (loop.continuesForward)
            loop.continueJumps.push_back(root.parser.emitJump(OpCode::OP_Long_Jump));
        else
            root.parser.emitLoop(loop.loopStart);
    }

    void AstCompiler::visitStatement(DPrintStatement* stmt)
    {
        stmt->expr->accept(this);

        setLine(stmt->token);
        root.parser.writeByte(OpCode::OP_Debug_Print);
    }
}
