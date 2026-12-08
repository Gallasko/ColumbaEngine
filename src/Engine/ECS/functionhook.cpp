#include "stdafx.h"

#include "functionhook.h"

#include <filesystem>
#include <functional>
#include <set>

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "ECS/sysmodule.h"
#include "Interpreter/lexer.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"

namespace pg
{
    namespace
    {
        using ExprVisit = std::function<void(const ExprPtr&)>;
        using StmtVisit = std::function<void(const StatementPtr&)>;

        void walkStatement(const StatementPtr& stmt, const ExprVisit& onExpr, const StmtVisit& onStmt);

        // Every expression under `expr` (itself included), and the statements of the functions written in it
        void walkExpression(const ExprPtr& expr, const ExprVisit& onExpr, const StmtVisit& onStmt)
        {
            if (not expr)
                return;

            onExpr(expr);

            auto each = [&](std::queue<ExprPtr> queue) {
                while (not queue.empty())
                {
                    walkExpression(queue.front(), onExpr, onStmt);
                    queue.pop();
                }
            };

            switch (expr->kind())
            {
                case AstKind::BinaryExpression:
                {
                    auto e = std::static_pointer_cast<BinaryExpression>(expr);
                    walkExpression(e->leftExpr, onExpr, onStmt);
                    walkExpression(e->rightExpr, onExpr, onStmt);
                    break;
                }
                case AstKind::LogicExpression:
                {
                    auto e = std::static_pointer_cast<LogicExpression>(expr);
                    walkExpression(e->leftExpr, onExpr, onStmt);
                    walkExpression(e->rightExpr, onExpr, onStmt);
                    break;
                }
                case AstKind::UnaryExpression: walkExpression(std::static_pointer_cast<UnaryExpression>(expr)->expr, onExpr, onStmt); break;
                case AstKind::PreFixExpression: walkExpression(std::static_pointer_cast<PreFixExpression>(expr)->expr, onExpr, onStmt); break;
                case AstKind::PostFixExpression: walkExpression(std::static_pointer_cast<PostFixExpression>(expr)->expr, onExpr, onStmt); break;
                case AstKind::CompoundAtom: walkExpression(std::static_pointer_cast<CompoundAtom>(expr)->expr, onExpr, onStmt); break;
                case AstKind::List:
                {
                    auto entries = std::static_pointer_cast<List>(expr)->entries;

                    while (not entries.empty())
                    {
                        walkExpression(entries.front().key, onExpr, onStmt);
                        walkExpression(entries.front().value, onExpr, onStmt);
                        entries.pop();
                    }

                    break;
                }
                case AstKind::AnonymousFunction:
                {
                    auto e = std::static_pointer_cast<AnonymousFunction>(expr);
                    each(e->parameters);
                    walkStatement(e->body, onExpr, onStmt);
                    break;
                }
                case AstKind::IndexGet:
                {
                    auto e = std::static_pointer_cast<IndexGet>(expr);
                    walkExpression(e->object, onExpr, onStmt);
                    walkExpression(e->index, onExpr, onStmt);
                    break;
                }
                case AstKind::IndexSet:
                {
                    auto e = std::static_pointer_cast<IndexSet>(expr);
                    walkExpression(e->object, onExpr, onStmt);
                    walkExpression(e->index, onExpr, onStmt);
                    walkExpression(e->value, onExpr, onStmt);
                    break;
                }
                case AstKind::Assign: walkExpression(std::static_pointer_cast<Assign>(expr)->expr, onExpr, onStmt); break;
                case AstKind::CallExpression:
                {
                    auto e = std::static_pointer_cast<CallExpression>(expr);
                    walkExpression(e->caller, onExpr, onStmt);
                    each(e->args);
                    break;
                }
                case AstKind::Get: walkExpression(std::static_pointer_cast<Get>(expr)->object, onExpr, onStmt); break;
                case AstKind::Set:
                {
                    auto e = std::static_pointer_cast<Set>(expr);
                    walkExpression(e->object, onExpr, onStmt);
                    walkExpression(e->value, onExpr, onStmt);
                    break;
                }
                default:
                    break;
            }
        }

        // Every statement under `stmt` (itself included) and every expression in them
        void walkStatement(const StatementPtr& stmt, const ExprVisit& onExpr, const StmtVisit& onStmt)
        {
            if (not stmt)
                return;

            onStmt(stmt);

            auto each = [&](std::queue<StatementPtr> queue) {
                while (not queue.empty())
                {
                    walkStatement(queue.front(), onExpr, onStmt);
                    queue.pop();
                }
            };

            switch (stmt->kind())
            {
                case AstKind::ExpressionStatement: walkExpression(std::static_pointer_cast<ExpressionStatement>(stmt)->expr, onExpr, onStmt); break;
                case AstKind::VariableStatement: walkExpression(std::static_pointer_cast<VariableStatement>(stmt)->expr, onExpr, onStmt); break;
                case AstKind::FunctionStatement:
                {
                    auto s = std::static_pointer_cast<FunctionStatement>(stmt);
                    auto parameters = s->parameters;

                    while (not parameters.empty())
                    {
                        walkExpression(parameters.front(), onExpr, onStmt);
                        parameters.pop();
                    }

                    walkStatement(s->body, onExpr, onStmt);
                    break;
                }
                case AstKind::ClassStatement:
                {
                    auto methods = std::static_pointer_cast<ClassStatement>(stmt)->methods;

                    while (not methods.empty())
                    {
                        walkStatement(methods.front(), onExpr, onStmt);
                        methods.pop();
                    }

                    break;
                }
                case AstKind::BlockStatement: each(std::static_pointer_cast<BlockStatement>(stmt)->statements); break;
                case AstKind::IfStatement:
                {
                    auto s = std::static_pointer_cast<IfStatement>(stmt);
                    walkExpression(s->condition, onExpr, onStmt);
                    walkStatement(s->thenBranch, onExpr, onStmt);
                    walkStatement(s->elseBranch, onExpr, onStmt);
                    break;
                }
                case AstKind::WhileStatement:
                {
                    auto s = std::static_pointer_cast<WhileStatement>(stmt);
                    walkExpression(s->condition, onExpr, onStmt);
                    walkStatement(s->body, onExpr, onStmt);
                    break;
                }
                case AstKind::ReturnStatement: walkExpression(std::static_pointer_cast<ReturnStatement>(stmt)->value, onExpr, onStmt); break;
                case AstKind::ForStatement:
                {
                    auto s = std::static_pointer_cast<ForStatement>(stmt);
                    walkStatement(s->initializer, onExpr, onStmt);
                    walkExpression(s->condition, onExpr, onStmt);
                    walkExpression(s->increment, onExpr, onStmt);
                    walkStatement(s->body, onExpr, onStmt);
                    break;
                }
                case AstKind::ForInStatement:
                {
                    auto s = std::static_pointer_cast<ForInStatement>(stmt);
                    walkStatement(s->initializer, onExpr, onStmt);
                    walkExpression(s->iterable, onExpr, onStmt);
                    walkStatement(s->body, onExpr, onStmt);
                    break;
                }
                case AstKind::DPrintStatement: walkExpression(std::static_pointer_cast<DPrintStatement>(stmt)->expr, onExpr, onStmt); break;
                default:
                    break;
            }
        }

        // The names a function body reads or assigns, and the names it declares itself (its locals)
        struct NamesOfFunction
        {
            std::set<std::string> used;
            std::set<std::string> declared;

            void collect(std::queue<ExprPtr> parameters, const StatementPtr& body)
            {
                while (not parameters.empty())
                {
                    if (parameters.front()->kind() == AstKind::Var)
                        declared.insert(std::static_pointer_cast<Var>(parameters.front())->name.text);

                    parameters.pop();
                }

                walkStatement(body,
                    [this](const ExprPtr& expr) {
                        switch (expr->kind())
                        {
                            case AstKind::Var: used.insert(std::static_pointer_cast<Var>(expr)->name.text); break;
                            case AstKind::Assign: used.insert(std::static_pointer_cast<Assign>(expr)->name.text); break;
                            case AstKind::PreFixExpression: used.insert(std::static_pointer_cast<PreFixExpression>(expr)->name.text); break;
                            case AstKind::PostFixExpression: used.insert(std::static_pointer_cast<PostFixExpression>(expr)->name.text); break;
                            case AstKind::AnonymousFunction:
                            {
                                auto parameters = std::static_pointer_cast<AnonymousFunction>(expr)->parameters;

                                while (not parameters.empty())
                                {
                                    if (parameters.front()->kind() == AstKind::Var)
                                        declared.insert(std::static_pointer_cast<Var>(parameters.front())->name.text);

                                    parameters.pop();
                                }

                                break;
                            }
                            default: break;
                        }
                    },
                    [this](const StatementPtr& stmt) {
                        switch (stmt->kind())
                        {
                            case AstKind::VariableStatement: declared.insert(std::static_pointer_cast<VariableStatement>(stmt)->name.text); break;
                            case AstKind::FunctionStatement: declared.insert(std::static_pointer_cast<FunctionStatement>(stmt)->name.text); break;
                            case AstKind::ForInStatement: declared.insert(std::static_pointer_cast<ForInStatement>(stmt)->varName.text); break;
                            default: break;
                        }
                    });
            }
        };

        std::string fileName(const std::string& path)
        {
            auto slash = path.find_last_of("/\\");

            return slash == std::string::npos ? path : path.substr(slash + 1);
        }
    }

    std::optional<FunctionHookRef> functionHookRef(VM* vm, Value value, std::string& error)
    {
        if (not IS_CLOSURE(value))
        {
            error = "a handler must be a function or a script path";
            return std::nullopt;
        }

        auto function = vm->asClosure(value)->function;

        if (function->upvalueCount > 0)
        {
            error = "a handler function cannot capture a local of the function around it: share it through a component, or sysData inside a system";
            return std::nullopt;
        }

        if (function->sourceFile.empty() or function->sourceLine <= 0)
        {
            error = "a handler function must be written in a .pg file compiled from source (AST front end)";
            return std::nullopt;
        }

        FunctionHookRef ref;
        ref.file = function->sourceFile;
        ref.line = function->sourceLine;
        ref.column = function->sourceColumn;

        // An anonymous function is compiled under the name of its `fun` keyword
        ref.name = function->name == "fun" ? "" : function->name;

        ref.program = vm->currentFileName;

        return ref;
    }

    bool keepModuleDeclarations(std::queue<StatementPtr>& statements, std::string&)
    {
        std::queue<StatementPtr> kept;

        while (not statements.empty())
        {
            auto stmt = statements.front();
            statements.pop();

            // The parser gives an empty statement for what ends a file after an if/else or a loop
            if (not stmt)
                continue;

            switch (stmt->kind())
            {
                case AstKind::ImportStatement:
                case AstKind::FunctionStatement:
                case AstKind::ClassStatement:
                case AstKind::VariableStatement:
                    kept.push(stmt);
                    break;

                default:
                    break;
            }
        }

        statements = std::move(kept);

        return true;
    }

    bool keepSystemDeclarations(std::queue<StatementPtr>& statements, std::string&)
    {
        std::queue<StatementPtr> kept;
        std::set<std::string> builders;

        // What a statement does that matters here: a call of createSystem or onCollision, a call at all,
        // a read of a variable holding a builder
        struct Seen
        {
            bool declares = false;
            bool calls = false;
            bool usesBuilder = false;
        };

        const auto look = [&builders](const StatementPtr& stmt) {
            Seen seen;

            walkStatement(stmt,
                [&](const ExprPtr& expr) {
                    if (expr->kind() == AstKind::Var and builders.count(std::static_pointer_cast<Var>(expr)->name.text))
                        seen.usesBuilder = true;

                    if (expr->kind() != AstKind::CallExpression)
                        return;

                    seen.calls = true;

                    const auto caller = std::static_pointer_cast<CallExpression>(expr)->caller;
                    std::string name;

                    if (caller->kind() == AstKind::Var)
                        name = std::static_pointer_cast<Var>(caller)->name.text;
                    else if (caller->kind() == AstKind::Get)
                        name = std::static_pointer_cast<Get>(caller)->name.text;

                    if (name == "createSystem" or name == "onCollision")
                        seen.declares = true;
                },
                [](const StatementPtr&) {});

            return seen;
        };

        while (not statements.empty())
        {
            auto stmt = statements.front();
            statements.pop();

            // The parser gives an empty statement for what ends a file after an if/else or a loop
            if (not stmt)
                continue;

            switch (stmt->kind())
            {
                case AstKind::ImportStatement:
                case AstKind::FunctionStatement:
                case AstKind::ClassStatement:
                    kept.push(stmt);
                    break;

                case AstKind::VariableStatement:
                {
                    auto variable = std::static_pointer_cast<VariableStatement>(stmt);
                    const auto seen = look(stmt);

                    if (seen.declares)
                    {
                        builders.insert(variable->name.text);
                        kept.push(stmt);
                    }
                    else if (not seen.calls or seen.usesBuilder)
                    {
                        kept.push(stmt);
                    }

                    break;
                }

                default:
                {
                    const auto seen = look(stmt);

                    if (seen.declares or seen.usesBuilder)
                        kept.push(stmt);

                    break;
                }
            }
        }

        statements = std::move(kept);

        return true;
    }

    std::string functionHookKey(const FunctionHookRef& ref)
    {
        return ref.file + "#" + std::to_string(ref.line) + ":" + std::to_string(ref.column);
    }

    bool buildHookProgram(std::queue<StatementPtr>& statements, const FunctionHookRef& ref, std::string& error)
    {
        std::queue<StatementPtr> kept;
        std::set<std::string> topLevelVariables;

        std::shared_ptr<FunctionStatement> namedHandler;
        std::shared_ptr<AnonymousFunction> anonymousHandler;

        const auto at = [&ref](const Token& token) {
            return static_cast<int>(token.line) == ref.line and static_cast<int>(token.column) == ref.column;
        };

        while (not statements.empty())
        {
            auto stmt = statements.front();
            statements.pop();

            // The parser gives an empty statement for what ends a file after an if/else or a loop
            if (not stmt)
                continue;

            // The handler, wherever it is written
            walkStatement(stmt,
                [&](const ExprPtr& expr) {
                    if (not anonymousHandler and expr->kind() == AstKind::AnonymousFunction and at(std::static_pointer_cast<AnonymousFunction>(expr)->token))
                        anonymousHandler = std::static_pointer_cast<AnonymousFunction>(expr);
                },
                [&](const StatementPtr& inner) {
                    if (not namedHandler and inner->kind() == AstKind::FunctionStatement and at(std::static_pointer_cast<FunctionStatement>(inner)->name))
                        namedHandler = std::static_pointer_cast<FunctionStatement>(inner);
                });

            switch (stmt->kind())
            {
                case AstKind::ImportStatement:
                case AstKind::FunctionStatement:
                case AstKind::ClassStatement:
                    kept.push(stmt);
                    break;

                case AstKind::VariableStatement:
                {
                    auto variable = std::static_pointer_cast<VariableStatement>(stmt);

                    if (variable->isConst)
                        kept.push(stmt);
                    else
                        topLevelVariables.insert(variable->name.text);

                    break;
                }

                default:
                    break;
            }
        }

        const std::string where = fileName(ref.file) + ":" + std::to_string(ref.line);

        if (not namedHandler and not anonymousHandler)
        {
            error = "the handler function at " + where + " was not found in " + ref.file + " (was the file changed since it was run?)";
            return false;
        }

        // A handler sees the file's functions, consts and imports, not its variables
        NamesOfFunction names;

        if (namedHandler)
            names.collect(namedHandler->parameters, namedHandler->body);
        else
            names.collect(anonymousHandler->parameters, anonymousHandler->body);

        for (const auto& name : names.used)
        {
            if (topLevelVariables.count(name) and not names.declared.count(name))
            {
                error = "the handler function at " + where + " uses '" + name + "', a variable of " + fileName(ref.file) + ": share it through a component, or sysData inside a system";
                return false;
            }
        }

        // The hook program ends by calling the handler
        ExprPtr callee;
        Token paren;

        if (namedHandler)
        {
            // The declaration found at the handler's place, called as itself: not a global of its name, which
            // may be another function (a nested declaration, or a top-level one declared again later)
            callee = std::make_shared<AnonymousFunction>(namedHandler->name, namedHandler->parameters, namedHandler->body);
            paren = namedHandler->name;
        }
        else
        {
            callee = anonymousHandler;
            paren = anonymousHandler->token;
        }

        auto call = std::make_shared<ExpressionStatement>(std::make_shared<CallExpression>(callee, paren, std::queue<ExprPtr>{}));
        call->line = static_cast<unsigned>(ref.line);

        kept.push(call);

        statements = std::move(kept);

        return true;
    }

    std::string compileHandlerProgram(EntitySystem* ecs, const FunctionHookRef& ref, const std::string& source,
                                      StandardSystemImpl* sysCtx, std::vector<char>& out, VM* compiled, bool* refused)
    {
        // Compiled as the declaring file (its imports resolve from its folder), reduced to the hook program
        auto compiler = std::make_unique<VM>();
        ecs->setupVm(*compiler);

        compiler->addNativeModule("sys", SystemModule{sysCtx});

        // Imports are found from the running program's folder, as they were in the run (a module's own
        // imports too); the functions made are the declaring file's
        compiler->currentFileName = ref.program.empty() ? ref.file : ref.program;

        if (compiler->currentFileName != ref.file)
            compiler->compilingModule = ref.file;

        std::string transformError;
        compiler->astTransform = [&ref, &transformError](std::queue<StatementPtr>& statements, std::string& message) {
            const bool ok = buildHookProgram(statements, ref, message);

            if (not ok)
                transformError = message;

            return ok;
        };

        compiler->astModuleTransform = keepModuleDeclarations;

        Lexer lexer;
        lexer.readFromText(source);

        if (refused)
            *refused = false;

        if (not compiler->compileToBytecode(lexer.getTokens(), out))
        {
            if (refused)
                *refused = not transformError.empty();

            return transformError.empty() ? "the handler function at " + functionHookKey(ref) + " does not compile, see the VM log" : transformError;
        }

        if (compiled)
        {
            compiled->typedNatives.insert(compiled->typedNatives.end(), compiler->typedNatives.begin(), compiler->typedNatives.end());
            compiled->nativeOutcomes.insert(compiled->nativeOutcomes.end(), compiler->nativeOutcomes.begin(), compiler->nativeOutcomes.end());
        }

        return "";
    }

    std::vector<FunctionHookRef> handlerCandidates(const std::queue<StatementPtr>& statements, const std::string& file, const std::string& program)
    {
        std::vector<std::shared_ptr<AnonymousFunction>> anonymous;
        std::vector<std::shared_ptr<FunctionStatement>> declared;

        // The names read as a value: every variable read that is not the callee of a call
        std::set<const Expression*> callees;
        std::set<std::string> readAsValue;

        auto queue = statements;

        while (not queue.empty())
        {
            walkStatement(queue.front(),
                [&](const ExprPtr& expr) {
                    switch (expr->kind())
                    {
                        case AstKind::AnonymousFunction: anonymous.push_back(std::static_pointer_cast<AnonymousFunction>(expr)); break;

                        // A call is seen before its callee
                        case AstKind::CallExpression: callees.insert(std::static_pointer_cast<CallExpression>(expr)->caller.get()); break;

                        case AstKind::Var:
                            if (not callees.count(expr.get()))
                                readAsValue.insert(std::static_pointer_cast<Var>(expr)->name.text);

                            break;

                        default:
                            break;
                    }
                },
                [&](const StatementPtr& stmt) {
                    if (stmt->kind() == AstKind::FunctionStatement)
                        declared.push_back(std::static_pointer_cast<FunctionStatement>(stmt));
                });

            queue.pop();
        }

        auto refAt = [&file, &program](const Token& token, const std::string& name) {
            FunctionHookRef ref;
            ref.file = file;
            ref.line = static_cast<int>(token.line);
            ref.column = static_cast<int>(token.column);
            ref.name = name;
            ref.program = program;
            return ref;
        };

        std::vector<FunctionHookRef> candidates;

        for (const auto& function : declared)
            if (readAsValue.count(function->name.text))
                candidates.push_back(refAt(function->name, function->name.text));

        for (const auto& function : anonymous)
            candidates.push_back(refAt(function->token, ""));

        return candidates;
    }

    std::string precompiledHandlerPath(const FunctionHookRef& ref)
    {
        return std::filesystem::path(ref.file).lexically_normal().generic_string() + ".handlers/" + std::to_string(ref.line) + "_"
             + std::to_string(ref.column) + ".pgc";
    }
}
