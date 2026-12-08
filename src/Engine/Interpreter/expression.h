#pragma once

#include <cstdint>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <vector>

#include "token.h"
#include "Memory/elementtype.h"

namespace pg
{
    // Forward declarations
    class Visitor;
    class Statement;

    /**
     * @brief What a node of the tree is, expression or statement: kind() is getType() as a value,
     * for the passes that ask it of every node (a string made and compared each time cost them)
     */
    enum class AstKind : uint8_t
    {
        // Expressions
        BinaryExpression, LogicExpression, UnaryExpression, PreFixExpression, PostFixExpression,
        CompoundAtom, Atom, NoneAtom, List, AnonymousFunction, IndexGet, IndexSet, This, Var,
        Assign, CallExpression, Get, Set,

        // Statements
        ExpressionStatement, VariableStatement, FunctionStatement, ClassStatement, BlockStatement,
        IfStatement, WhileStatement, ReturnStatement, ForStatement, ForInStatement, BreakStatement,
        ContinueStatement, DPrintStatement, ImportStatement
    };

    /**
     * @class Expression
     * 
     * 
     */
    class Expression
    {
    public:
        Expression() {}
        virtual ~Expression() {}

        virtual void accept(Visitor* visitor) = 0;
        virtual std::string prettyPrint() const = 0;
        virtual std::string getName() const = 0;
        virtual std::string getType() const = 0;
        virtual AstKind kind() const = 0;
    };

    typedef std::shared_ptr<Expression> ExprPtr;

    // What the whole-program analysis found of an expression, marked on it by ProgramConstsPass (O3 only). A mark
    // not set means nothing is known: an expression a pass makes has none, a copy of one too

    // Classes by name, "{}" for a table or a list made by a literal; nullptr: not known
    using ClassSet = std::shared_ptr<const std::set<std::string>>;

    // A field a call may write: of an instance of `className` ("*": of any class), `field` ("*": every field)
    struct FieldWrite
    {
        std::string className;
        std::string field;

        bool operator==(const FieldWrite& other) const { return className == other.className and field == other.field; }
        bool operator<(const FieldWrite& other) const { return className != other.className ? className < other.className : field < other.field; }
    };

    using FieldWrites = std::shared_ptr<const std::vector<FieldWrite>>;  // nullptr: may write anything

    struct ListElement
    {
        ExprPtr key;
        ExprPtr value;

        /** True when the entry was written as 'key: value' (explicit keys emit as string constants on the VM side) */
        bool explicitKey = false;
    };

    struct BinaryExpression : public Expression
    {
        BinaryExpression(ExprPtr leftExpr, const Token& token, ExprPtr rightExpr) : Expression(), leftExpr(leftExpr), op(token), rightExpr(rightExpr) {}
        ~BinaryExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return leftExpr->prettyPrint() + " " + op.text + " " + rightExpr->prettyPrint(); }
        virtual std::string getName() const override { return op.text; }
        virtual std::string getType() const override { return "BinaryExpression"; }
        virtual AstKind kind() const override { return AstKind::BinaryExpression; }

        ExprPtr leftExpr;
        Token op;
        ExprPtr rightExpr;    
    };

    struct LogicExpression : public Expression
    {
        LogicExpression(ExprPtr leftExpr, const Token& token, ExprPtr rightExpr) : Expression(), leftExpr(leftExpr), op(token), rightExpr(rightExpr) {}
        ~LogicExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return leftExpr->prettyPrint() + " " + op.text + " " + rightExpr->prettyPrint(); }
        virtual std::string getName() const override { return op.text; }
        virtual std::string getType() const override { return "LogicExpression"; }
        virtual AstKind kind() const override { return AstKind::LogicExpression; }

        ExprPtr leftExpr;
        Token op;
        ExprPtr rightExpr;    
    };

    struct UnaryExpression : public Expression
    {
        UnaryExpression(ExprPtr expr, const Token& token) : Expression(), op(token), expr(expr) {}
        ~UnaryExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return op.text + " " + expr->prettyPrint(); }
        virtual std::string getName() const override { return op.text; }
        virtual std::string getType() const override { return "UnaryExpression"; }
        virtual AstKind kind() const override { return AstKind::UnaryExpression; }

        Token op;
        ExprPtr expr;
    };

    struct PreFixExpression : public Expression
    {
        PreFixExpression(ExprPtr expr, const Token& token, const Token& name) : Expression(), op(token), name(name), expr(expr) {}
        ~PreFixExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return name.text + " " + expr->prettyPrint(); }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "PreFixExpression"; }
        virtual AstKind kind() const override { return AstKind::PreFixExpression; }
        
        Token op;
        Token name;
        ExprPtr expr;
    };

    struct PostFixExpression : public Expression
    {
        PostFixExpression(ExprPtr expr, const Token& token, const Token& name) : Expression(), op(token), name(name), expr(expr) {}
        ~PostFixExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return name.text + " " + expr->prettyPrint(); }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "PostFixExpression"; }
        virtual AstKind kind() const override { return AstKind::PostFixExpression; }

        Token op;
        Token name;
        ExprPtr expr;
    };

    struct CompoundAtom : public Expression
    {
        CompoundAtom(ExprPtr expr) : Expression(), expr(expr) {}
        ~CompoundAtom() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return expr->prettyPrint(); }
        virtual std::string getName() const override { return expr->getName(); }
        virtual std::string getType() const override { return "CompoundAtom"; }
        virtual AstKind kind() const override { return AstKind::CompoundAtom; }

        ExprPtr expr;
    };

    struct Atom : public Expression
    {
        template <typename Type>
        explicit Atom(const Type& value) : Expression(), value(value) { }
        ~Atom() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return value.toString(); }
        virtual std::string getName() const override { return value.toString(); }
        virtual std::string getType() const override { return "Atom"; }
        virtual AstKind kind() const override { return AstKind::Atom; }

        ElementType value;
    };

    // The none literal. It is not an Atom because ElementType has no none type, an Atom would read as the int 0 in the passes
    struct NoneAtom : public Expression
    {
        NoneAtom() : Expression() {}
        ~NoneAtom() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "none"; }
        virtual std::string getName() const override { return "none"; }
        virtual std::string getType() const override { return "NoneAtom"; }
        virtual AstKind kind() const override { return AstKind::NoneAtom; }
    };

    struct List : public Expression
    {
        List(ExprPtr self, const Token& token, const std::queue<ListElement>& elements) : Expression(), self(self), squareBracket(token), entries(elements) { }
        ~List() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { auto a = entries; std::string res = ""; while(a.size() > 0) { res += "[" + a.front().key->prettyPrint() + "]: " + a.front().value->prettyPrint() + ", "; a.pop();}  return "List Node with values: " + res; }
        virtual std::string getName() const override { return "List"; }
        virtual std::string getType() const override { return "List"; }
        virtual AstKind kind() const override { return AstKind::List; }

        ExprPtr self;
        Token squareBracket;
        std::queue<ListElement> entries;

        /** True when the literal was written with braces '{...}' (always a table on the VM side) */
        bool braceForm = false;

        /** True when at least one entry used an explicit 'key: value' form */
        bool hasExplicitKeys = false;
    };

    /**
     * Anonymous function expression: fun(params) { body }
     *
     * Only supported by the bytecode front-end; the tree-walking interpreter
     * predates this syntax and never executes it.
     */
    struct AnonymousFunction : public Expression
    {
        AnonymousFunction(const Token& token, const std::queue<ExprPtr>& parameters, std::shared_ptr<Statement> body) : Expression(), token(token), parameters(parameters), body(body) {}
        ~AnonymousFunction() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { auto p = parameters; std::string res = ""; while (p.size() > 0) { res += p.front()->prettyPrint() + ", "; p.pop(); } return "Anonymous function with parameters: " + res; }
        virtual std::string getName() const override { return "fun"; }
        virtual std::string getType() const override { return "AnonymousFunction"; }
        virtual AstKind kind() const override { return AstKind::AnonymousFunction; }

        Token token;
        std::queue<ExprPtr> parameters;
        std::shared_ptr<Statement> body;
    };

    /**
     * Subscript read: object[index]
     *
     * The structured fields are used by the bytecode front-end; 'desugared'
     * holds the equivalent 'object.at(index)' call chain executed by the
     * tree-walking interpreter and resolved by the resolver (children are
     * shared between both forms).
     */
    struct IndexGet : public Expression
    {
        IndexGet(ExprPtr object, ExprPtr index, const Token& bracket) : Expression(), object(object), index(index), bracket(bracket) {}
        ~IndexGet() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Index get: " + object->prettyPrint() + "[" + index->prettyPrint() + "]"; }
        virtual std::string getName() const override { return "IndexGet"; }
        virtual std::string getType() const override { return "IndexGet"; }
        virtual AstKind kind() const override { return AstKind::IndexGet; }

        ExprPtr object;
        ExprPtr index;
        Token bracket;

        /** Equivalent 'object.at(index)' call for the tree-walking path */
        ExprPtr desugared;

        // Marked: a read of a counted loop that reads an entry the list holds (ast::ProgramEffects::inRange)
        bool inRange = false;
    };

    /**
     * Subscript write: object[index] = value
     *
     * Same structured/desugared split as IndexGet; 'desugared' holds the
     * equivalent 'object.set(index, value)' call chain.
     */
    struct IndexSet : public Expression
    {
        IndexSet(ExprPtr object, ExprPtr index, ExprPtr value, const Token& bracket) : Expression(), object(object), index(index), value(value), bracket(bracket) {}
        ~IndexSet() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Index set: " + object->prettyPrint() + "[" + index->prettyPrint() + "] = " + value->prettyPrint(); }
        virtual std::string getName() const override { return "IndexSet"; }
        virtual std::string getType() const override { return "IndexSet"; }
        virtual AstKind kind() const override { return AstKind::IndexSet; }

        ExprPtr object;
        ExprPtr index;
        ExprPtr value;
        Token bracket;

        // Written by `+=` and the like: value is `object[index] op right`, the same object and index
        bool compound = false;

        // Written by `t[k]++` or `t[k]--` (compound): what it leaves is the value read, not the one written
        bool postfix = false;

        /** Equivalent 'object.set(index, value)' call for the tree-walking path */
        ExprPtr desugared;

        // Marked: the classes of the objects it may write into (every field of them, unless the key is a constant
        // string); nullptr: any object
        ClassSet targetClasses;
    };

    struct This : public Expression
    {
        explicit This(const Token& token) : Expression(), name(token) { }
        ~This() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "This."; }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "This"; }
        virtual AstKind kind() const override { return AstKind::This; }

        Token name;
    };

    struct Var : public Expression
    {
        explicit Var(const Token& token) : Expression(), name(token) { }
        ~Var() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Variable '" + name.text + "'."; }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "Var"; }
        virtual AstKind kind() const override { return AstKind::Var; }

        Token name;
    };

    struct Assign : public Expression
    {
        explicit Assign(const Token& token, ExprPtr expr) : Expression(), name(token), expr(expr) { }
        ~Assign() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Assign: " + expr->prettyPrint() + " to variable '" + name.text + "'."; }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "Assign"; }
        virtual AstKind kind() const override { return AstKind::Assign; }

        Token name;
        ExprPtr expr;
    };

    struct CallExpression : public Expression
    {
        CallExpression(ExprPtr caller, const Token& paren, const std::queue<ExprPtr>& args) : Expression(), caller(caller), paren(paren), args(args) {}
        ~CallExpression() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { auto a = args; std::string res = ""; while(a.size() > 0) { res += a.front()->prettyPrint() + ", "; a.pop();}  return "Function call: " + caller->prettyPrint() + " with arguments: " + res; }
        virtual std::string getName() const override { return caller->getName(); }
        virtual std::string getType() const override { return "CallExpression"; }
        virtual AstKind kind() const override { return AstKind::CallExpression; }

        ExprPtr caller;
        Token paren;
        std::queue<ExprPtr> args;

        // Marked: the fields of the instances it may write, what it runs included; nullptr: anything
        FieldWrites fieldWrites;

        // Written by ListMethodsPass from a list's method call (`v.push(x)` made `__push(v, x)`, O2 and
        // above): only such a push statement may compile to OP_List_Push, a `__push` written by hand never
        bool listMethod = false;
    };

    struct Get : public Expression
    {
        Get(ExprPtr object, const Token& name) : Expression(), object(object), name(name) {}
        ~Get() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Get property: " + name.text + " of object: " + object->prettyPrint(); }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "Get"; }
        virtual AstKind kind() const override { return AstKind::Get; }

        ExprPtr object;
        Token name;

        // Marked: the object read is surely an instance of one of these; nullptr: not known
        ClassSet instanceClasses;
    };

    struct Set : public Expression
    {
        Set(ExprPtr object, const Token& name, ExprPtr value) : Expression(), object(object), name(name), value(value) {}
        ~Set() {}

        virtual void accept(Visitor* visitor) override;
        virtual std::string prettyPrint() const override { return "Set property: " + name.text + " of object: " + object->prettyPrint(); }
        virtual std::string getName() const override { return name.text; }
        virtual std::string getType() const override { return "Set"; }
        virtual AstKind kind() const override { return AstKind::Set; }

        ExprPtr object;
        Token name;
        ExprPtr value;

        // Written by `+=` and the like: value is `object.name op right`, the same object
        bool compound = false;

        // Written by `t.n++` or `t.n--` (compound): what it leaves is the value read, not the one written
        bool postfix = false;

        // Marked: the classes of the objects it may write into; nullptr: any object
        ClassSet targetClasses;
    };
}