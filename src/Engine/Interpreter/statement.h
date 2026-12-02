#pragma once

#include <string>
#include <queue>
#include <vector>

#include "expression.h"
#include "typespec.h"

namespace pg
{

    class Statement
    {
    public:
        Statement() {}
        virtual ~Statement() {}

        virtual void accept(Visitor* visitor) = 0;
        virtual std::string prettyPrint() const = 0;
        virtual std::string getType() const = 0;
        virtual AstKind kind() const = 0;

        unsigned line = 0;  // Where it starts, for what is said about it (Parser::declaration)
    };

    typedef std::shared_ptr<Statement> StatementPtr;

    struct ExpressionStatement : public Statement
    {
        ExpressionStatement(ExprPtr expression) : Statement(), expr(expression) {}
        ~ExpressionStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Expression statement: " + expr->prettyPrint(); }
        virtual std::string getType() const override { return "ExpressionStatement"; }
        virtual AstKind kind() const override { return AstKind::ExpressionStatement; }

        ExprPtr expr;
    };

    struct VariableStatement : public Statement
    {
        VariableStatement(const Token& name, ExprPtr expression) : Statement(), name(name), expr(expression) {}
        ~VariableStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { auto initializerValue = expr != nullptr ? expr->prettyPrint() : "null"; return "Assignment statement, set variable :" + name.text + ", to value: " + initializerValue; }
        virtual std::string getType() const override { return "VariableStatement"; }
        virtual AstKind kind() const override { return AstKind::VariableStatement; }

        Token name;
        ExprPtr expr;

        // `const name = ...`: an optimization hint. At the top of a script, the value is made on the
        // script's first run on a VM and kept by the later runs (the initializer is skipped); the
        // script promises it would make the same value again and never changes it. Elsewhere it is a `var`
        bool isConst = false;

        // A `var` the whole-program analysis found to be as good as a const (ProgramConstsPass), `isConst`
        // set with it. It was written a var: the passes that follow what the source says treat it as one
        bool inferredConst = false;

        // `constexpr name = ...`: a const the compiler must prove, at every level: made only of what is
        // the same on every run, and written by nothing but what makes it (the statements right after
        // it, joined). `isConst` set with it. What cannot be proved does not compile
        bool isConstexpr = false;
        bool proven = false;  // ProgramConstsPass proved it for this program

        // The top-level statements right after it that set its entries to constants, run with its
        // initializer and so kept with it (RunOncePass)
        std::vector<StatementPtr> keptFills;

        // `var name: type = ...`, nullptr when it has none: the value converts to it where it is set
        TypeSpecPtr type;
    };

    struct FunctionStatement : public Statement
    {
        FunctionStatement(const Token& name, const std::queue<ExprPtr>& parameters, StatementPtr body) : Statement(), name(name), parameters(parameters), body(body), parameterTypes(parameters.size()) {}
        ~FunctionStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override {auto p = parameters; std::string res = ""; while(p.size() > 0) { res += p.front()->prettyPrint() + ", "; p.pop();} return "Function statement :" + name.text + " with parameters: " + res; }
        virtual std::string getType() const override { return "FunctionStatement"; }
        virtual AstKind kind() const override { return AstKind::FunctionStatement; }

        // Defined once by the whole program and never written: made on the script's first run on a
        // VM and kept by the later runs, as a `const` is (RunOncePass)
        bool keptOnce = false;

        Token name;
        std::queue<ExprPtr> parameters;
        StatementPtr body;

        // `name: type` on each parameter, nullptr for one without: always as many as the parameters
        std::vector<TypeSpecPtr> parameterTypes;

        // `fun f(...): type`, nullptr when it has none
        TypeSpecPtr returnType;

        // `native fun`: compiled to C++ by the build when it can be (typed natives design)
        bool isNative = false;

        // A native fun that checked clean: the hash of its typed AST (aot/typed_sz.h), by which its C++ is
        // found when it is defined. Empty for every other function
        std::string nativeHash;
    };

    struct ClassStatement : public Statement
    {
        ClassStatement(const Token& name, const std::queue<std::shared_ptr<FunctionStatement>>& methods) : Statement(), name(name), methods(methods) {}
        ~ClassStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override {auto p = methods; std::string res = ""; while(p.size() > 0) { res += p.front()->prettyPrint() + "\n"; p.pop();} return "Class statement :" + name.text + " with methodes: " + "\n" + res; }
 
        virtual std::string getType() const override { return "ClassStatement"; }
 
        virtual AstKind kind() const override { return AstKind::ClassStatement; }

        Token name;
        std::queue<std::shared_ptr<FunctionStatement>> methods;
    };

    struct BlockStatement : public Statement
    {
        BlockStatement(const std::queue<StatementPtr>& statements) : Statement(), statements(statements) {}
        ~BlockStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override {auto p = statements; std::string res = ""; while(p.size() > 0) { res += p.front()->prettyPrint() + "\n"; p.pop();} return "Block Statement \n" + res; }
        virtual std::string getType() const override { return "BlockStatement"; }
        virtual AstKind kind() const override { return AstKind::BlockStatement; }

        std::queue<StatementPtr> statements;
    };

    struct IfStatement : public Statement
    {
        IfStatement(ExprPtr condition, StatementPtr thenBranch, StatementPtr elseBranch) : Statement(), condition(condition), thenBranch(thenBranch), elseBranch(elseBranch) {}
        ~IfStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "If statement, with condition: " + (condition ? condition->prettyPrint() : "null") + "\n" + (thenBranch ? thenBranch->prettyPrint() : "null") + "\n" + (elseBranch ? elseBranch->prettyPrint() : "null"); }
        virtual std::string getType() const override { return "IfStatement"; }
        virtual AstKind kind() const override { return AstKind::IfStatement; }

        ExprPtr condition;
        StatementPtr thenBranch;
        StatementPtr elseBranch;
    };

    struct WhileStatement : public Statement
    {
        WhileStatement(ExprPtr condition, StatementPtr body) : Statement(), condition(condition), body(body) {}
        ~WhileStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "while statement, with condition: " + condition->prettyPrint() + "\n" + body->prettyPrint(); }
        virtual std::string getType() const override { return "WhileStatement"; }
        virtual AstKind kind() const override { return AstKind::WhileStatement; }

        ExprPtr condition;
        StatementPtr body;
    };

    struct ReturnStatement : public Statement
    {
        ReturnStatement(const Token& name, ExprPtr value) : Statement(), name(name), value(value) {}
        ~ReturnStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Return statement with value: " + (value ? value->prettyPrint() : "null"); }
        virtual std::string getType() const override { return "ReturnStatement"; }
        virtual AstKind kind() const override { return AstKind::ReturnStatement; }

        Token name;
        ExprPtr value;
    };

    /**
     * C-style for loop: for (init; condition; increment) body
     *
     * The structured fields are used by the bytecode front-end and its
     * optimization passes; 'desugared' holds the equivalent while-loop form
     * executed by the tree-walking interpreter and resolved by the resolver
     * (children are shared pointers between both forms).
     */
    struct ForStatement : public Statement
    {
        ForStatement(StatementPtr initializer, ExprPtr condition, ExprPtr increment, StatementPtr body) : Statement(), initializer(initializer), condition(condition), increment(increment), body(body) {}
        ~ForStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "For statement with condition: " + (condition ? condition->prettyPrint() : "true") + "\n" + body->prettyPrint(); }
        virtual std::string getType() const override { return "ForStatement"; }
        virtual AstKind kind() const override { return AstKind::ForStatement; }

        StatementPtr initializer;
        ExprPtr condition;
        ExprPtr increment;
        StatementPtr body;

        /** Equivalent while-loop form for the tree-walking path */
        StatementPtr desugared;
    };

    /**
     * Range-based for loop: for (var name : iterable) body
     *
     * Same structured/desugared split as ForStatement; 'desugared' holds the
     * iterator-protocol while-loop (.it()/.begin()/.current()/.next()/.end())
     * the tree-walking interpreter executes.
     */
    struct ForInStatement : public Statement
    {
        ForInStatement(const Token& varName, StatementPtr initializer, ExprPtr iterable, StatementPtr body) : Statement(), varName(varName), initializer(initializer), iterable(iterable), body(body) {}
        ~ForInStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "ForIn statement over: " + iterable->prettyPrint() + "\n" + body->prettyPrint(); }
        virtual std::string getType() const override { return "ForInStatement"; }
        virtual AstKind kind() const override { return AstKind::ForInStatement; }

        Token varName;
        StatementPtr initializer;
        ExprPtr iterable;
        StatementPtr body;

        /** Equivalent iterator-protocol while-loop for the tree-walking path */
        StatementPtr desugared;
    };

    struct BreakStatement : public Statement
    {
        BreakStatement(const Token& token) : Statement(), token(token) {}
        ~BreakStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Break statement"; }
        virtual std::string getType() const override { return "BreakStatement"; }
        virtual AstKind kind() const override { return AstKind::BreakStatement; }

        Token token;
    };

    struct ContinueStatement : public Statement
    {
        ContinueStatement(const Token& token) : Statement(), token(token) {}
        ~ContinueStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Continue statement"; }
        virtual std::string getType() const override { return "ContinueStatement"; }
        virtual AstKind kind() const override { return AstKind::ContinueStatement; }

        Token token;
    };

    /** __dprint(expr) debug-output statement, used by the script test benches */
    struct DPrintStatement : public Statement
    {
        DPrintStatement(const Token& token, ExprPtr expr) : Statement(), token(token), expr(expr) {}
        ~DPrintStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "DPrint statement: " + expr->prettyPrint(); }
        virtual std::string getType() const override { return "DPrintStatement"; }
        virtual AstKind kind() const override { return AstKind::DPrintStatement; }

        Token token;
        ExprPtr expr;
    };

    struct ImportStatement : public Statement
    {
        ImportStatement(const Token& name, const std::queue<ExprPtr>& imports, ExprPtr importName, bool isNamed = false) : Statement(), name(name), imports(imports), importName(importName), isNamed(isNamed) {}
        ~ImportStatement() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override {auto p = imports; std::string res = ""; while(p.size() > 0) { res += "[" + p.front()->prettyPrint() + "], "; p.pop();} return "Importing: " + res + (importName != nullptr ? "as" + importName->prettyPrint() : ""); }
        virtual std::string getType() const override { return "ImportStatement"; }
        virtual AstKind kind() const override { return AstKind::ImportStatement; }

        Token name;
        std::queue<ExprPtr> imports;
        ExprPtr importName;

        bool isNamed;
    };

}