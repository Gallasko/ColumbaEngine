#include "stdafx.h"

#include "typed_sz.h"

#include "Compiler/ast/analysis/native_facts.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/ast_analysis.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"
#include "Interpreter/typespec.h"
#include "serialization.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <sstream>

namespace pg
{
    namespace aot
    {
        using namespace ast::analysis;

        std::string cxxLiteralBody(const std::string& text)
        {
            std::string out;

            for (unsigned char ch : text)
            {
                switch (ch)
                {
                    case '\\': out += "\\\\"; break;
                    case '"':  out += "\\\""; break;
                    case '\n': out += "\\n"; break;
                    case '\t': out += "\\t"; break;
                    case '\r': out += "\\r"; break;

                    default:
                        if (ch < 0x20 or ch >= 0x7f)
                        {
                            char octal[5];
                            std::snprintf(octal, sizeof(octal), "\\%03o", ch);
                            out += octal;
                        }
                        else
                            out += static_cast<char>(ch);
                }
            }

            return out;
        }

        namespace
        {
            // ---- Text

            std::string hexBits(double value)
            {
                uint64_t bits;
                std::memcpy(&bits, &value, sizeof(bits));

                char text[17];
                std::snprintf(text, sizeof(text), "%016" PRIx64, bits);
                return text;
            }

            // ---- Walks

            const CallFact* factOf(const FunctionTypes& in, const Expression* call)
            {
                for (const auto& fact : in.calls)
                    if (fact.call == call)
                        return &fact;

                return nullptr;
            }

            // Every value the local takes is a list literal: declared by a var holding one, never by a for-in,
            // and assigned only list literals
            bool holdsOnlyLiterals(const FunctionTypes& in, const std::string& key)
            {
                const FunctionStatement& f = *in.function;

                bool declared = false;
                bool literals = true;

                auto isLiteral = [](const ExprPtr& e) { return e and e->kind() == AstKind::List; };

                ast::eachStatement(f.body, [&](const StatementPtr& s) {
                    const auto it = in.localKeys.find(s.get());

                    if (it == in.localKeys.end() or it->second != key)
                        return;

                    if (s->kind() == AstKind::VariableStatement)
                    {
                        declared = true;
                        literals = literals and isLiteral(std::static_pointer_cast<VariableStatement>(s)->expr);
                    }
                    else if (s->kind() == AstKind::ForInStatement)
                        literals = false;
                });

                ast::eachExpr(f.body, [&](const ExprPtr& e) {
                    const auto it = in.localKeys.find(e.get());

                    if (it == in.localKeys.end() or it->second != key)
                        return;

                    if (e->kind() == AstKind::Assign and not isLiteral(std::static_pointer_cast<Assign>(e)->expr))
                        literals = false;
                });

                return declared and literals;
            }

            // Every read of the local uses the list where it is: an element read or write, a list method's
            // list, a walk. Read anywhere else (`var zs = ys`, `t.l = ys`, `g(ys)`), the list has another
            // name, which may be the one walked
            bool readOnlyInPlace(const FunctionTypes& in, const std::string& key)
            {
                const FunctionStatement& f = *in.function;

                std::set<const Expression*> keptHere;

                auto keep = [&](const ExprPtr& e) {
                    if (e and e->kind() == AstKind::Var)
                        keptHere.insert(e.get());
                };

                ast::eachExpr(f.body, [&](const ExprPtr& e) {
                    switch (e->kind())
                    {
                        case AstKind::IndexGet: keep(std::static_pointer_cast<IndexGet>(e)->object); return;
                        case AstKind::IndexSet: keep(std::static_pointer_cast<IndexSet>(e)->object); return;

                        case AstKind::CallExpression:
                        {
                            auto call = std::static_pointer_cast<CallExpression>(e);
                            const CallFact* fact = factOf(in, call.get());

                            if (fact and fact->what == CallFact::What::ListNative)
                                keep(listOperand(*call));
                            return;
                        }

                        default:
                            return;
                    }
                });

                ast::eachStatement(f.body, [&](const StatementPtr& s) {
                    if (s->kind() == AstKind::ForInStatement)
                        keep(std::static_pointer_cast<ForInStatement>(s)->iterable);
                });

                bool inPlace = true;

                ast::eachExpr(f.body, [&](const ExprPtr& e) {
                    const auto it = in.localKeys.find(e.get());

                    if (it == in.localKeys.end() or it->second != key)
                        return;

                    if (e->kind() == AstKind::Var and not keptHere.count(e.get()))
                        inPlace = false;
                });

                return inPlace;
            }

            // A local whose every value is a list literal of its function: it cannot be a list made elsewhere
            bool isFresh(const FunctionTypes& in, const std::string& key)
            {
                for (auto params = in.function->parameters; not params.empty(); params.pop())
                {
                    const auto it = in.localKeys.find(params.front().get());

                    if (it != in.localKeys.end() and it->second == key)
                        return false;
                }

                return holdsOnlyLiterals(in, key) and readOnlyInPlace(in, key);
            }

            // Whether `list` may be the walked list (`walked`: the walked local's key, empty in a callee)
            bool mayBeWalked(const FunctionTypes& in, const ExprPtr& list, const std::string& walked)
            {
                const ExprPtr& e = ast::unwrapParens(list);

                if (not e)
                    return true;

                if (e->kind() == AstKind::List)
                    return false;

                if (e->kind() == AstKind::Var)
                {
                    const auto it = in.localKeys.find(e.get());

                    if (it != in.localKeys.end() and it->second != walked and isFresh(in, it->second))
                        return false;
                }

                return true;
            }

            // Whether anything under `body` of `in` may resize the walked list, following calls into callees
            bool resizes(const FunctionTypes& in, const StatementPtr& body, const std::string& walked, std::set<const FunctionTypes*>& followed,
                         const NativeFacts& natives)
            {
                bool found = false;

                ast::eachExpr(body, [&](const ExprPtr& e) {
                    if (found)
                        return;

                    if (e->kind() == AstKind::IndexSet)
                    {
                        // xs[len] = v appends
                        found = mayBeWalked(in, std::static_pointer_cast<IndexSet>(e)->object, walked);
                        return;
                    }

                    if (e->kind() != AstKind::CallExpression)
                        return;

                    auto call = std::static_pointer_cast<CallExpression>(e);
                    const CallFact* fact = factOf(in, call.get());

                    if (not fact)
                        return;  // a call the typer never reached never runs

                    switch (fact->what)
                    {
                        case CallFact::What::ListNative:
                        {
                            // A list's method that writes its entries, under its `__` name
                            if (not natives.listWriter(listNativeName(methodName(fact->name))))
                                return;

                            found = mayBeWalked(in, listOperand(*call), walked);
                            return;
                        }

                        case CallFact::What::Script:
                        {
                            if (fact->callee and followed.insert(fact->callee).second)
                                found = resizes(*fact->callee, fact->callee->function->body, "", followed, natives);
                            return;
                        }

                        // Reading its arguments only, it leaves the walked list alone (Outside too: print)
                        case CallFact::What::Native:
                            found = not natives.readOnly(fact->name);
                            return;

                        default:
                            found = true;
                            return;
                    }
                });

                return found;
            }

            // ---- The typed AST

            class Writer
            {
            public:
                Writer(ProgramTypes& program, const std::vector<const FunctionTypes*>& reached) : reached(reached), natives(program.natives())
                {
                    // Ids by ProgramTypes::all() order among the reached ones
                    std::vector<const FunctionTypes*> ordered;

                    for (const FunctionTypes* t : program.all())
                        if (std::find(reached.begin(), reached.end(), t) != reached.end())
                            ordered.push_back(t);

                    for (size_t k = 0; k < ordered.size(); ++k)
                        ids[ordered[k]] = ordered[k]->function->name.text + "__" + std::to_string(k);
                }

                std::string idOf(const FunctionTypes* t) const
                {
                    const auto it = ids.find(t);

                    if (it == ids.end())
                        throw Unwritable(t ? static_cast<int>(t->function->name.line) : 0, "a call of a function not reached");

                    return it->second;
                }

                void native(const FunctionStatement& marked, const std::string& hash)
                {
                    archive.startSerialization("Native");

                    if (not hash.empty())
                        writeText("hash", hash);

                    writeText("name", marked.name.text);
                    writeText("entry", idOf(reached.front()));

                    archive.setValueName("functions");
                    archive.startSerialization("Vector");

                    for (const FunctionTypes* t : reached)
                        function(*t);

                    archive.endSerialization();
                    archive.endSerialization();
                }

                std::string result() const { return archive.container.str(); }

            private:
                const std::vector<const FunctionTypes*>& reached;
                const NativeFacts& natives;  // the typer's own: it outlives the writer
                std::map<const FunctionTypes*, std::string> ids;
                Archive archive;
                const FunctionTypes* current = nullptr;

                // ---- Attributes

                void writeText(const std::string& name, const std::string& value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(value, "string");
                }

                void writeInteger(const std::string& name, long long value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(std::to_string(value), "int");
                }

                void writeBoolean(const std::string& name, bool value)
                {
                    archive.setValueName(name);
                    archive.setAttribute(value ? "true" : "false", "bool");
                }

                void open(const std::string& name, const std::string& className)
                {
                    if (not name.empty())
                        archive.setValueName(name);

                    archive.startSerialization(className);
                }

                void close() { archive.endSerialization(); }

                // What a Call node runs: the native by its full name (a list's `push` is "__push"), and
                // `pure`: NativeFacts::reorderable, whether the generated code may run it in any order with
                // the other operands. Not NativeFlag::Pure (same arguments, same result): a Pure native
                // that may raise (substring, charAt) is not `pure` here
                void nativeRun(const std::string& native)
                {
                    writeText("native", native);
                    writeBoolean("pure", natives.reorderable(native));
                }

                // ---- Functions

                std::string keyOf(const void* node, int line) const
                {
                    const auto it = current->localKeys.find(node);

                    if (it == current->localKeys.end())
                        throw Unwritable(line, "a local the typer gave no key");

                    return it->second;
                }

                void function(const FunctionTypes& t)
                {
                    current = &t;
                    const FunctionStatement& f = *t.function;

                    open("", "Function");
                    writeText("id", idOf(&t));
                    writeText("name", f.name.text);
                    writeInteger("line", static_cast<long long>(f.name.line));

                    open("params", "Vector");
                    size_t index = 0;

                    for (auto params = f.parameters; not params.empty(); params.pop(), ++index)
                    {
                        open("", "Param");
                        writeText("key", keyOf(params.front().get(), static_cast<int>(f.name.line)));
                        writeText("type", index < t.parameters.size() ? t.parameters[index].text() : "unknown");

                        if (index < f.parameterTypes.size() and f.parameterTypes[index])
                            writeText("spec", f.parameterTypes[index]->text());

                        close();
                    }

                    close();

                    writeText("returns", t.returns.text());

                    if (f.returnType)
                        writeText("returnSpec", f.returnType->text());

                    open("locals", "Vector");

                    for (const auto& [key, type] : t.locals)
                    {
                        open("", "Local");
                        writeText("key", key);
                        writeText("type", type.text());
                        close();
                    }

                    close();

                    statement("body", f.body);
                    close();
                }

                // ---- Statements

                // A statement the typer never walked (past a return, say) never runs: it is not written
                bool walked(const StatementPtr& s) const
                {
                    if (s->kind() == AstKind::VariableStatement or s->kind() == AstKind::ForInStatement)
                        return current->localKeys.count(s.get()) > 0;

                    bool any = false;
                    bool typed = false;

                    ast::eachExpr(s, [&](const ExprPtr& e) {
                        any = true;
                        typed = typed or current->expressions.count(e.get()) > 0;
                    });

                    return typed or not any;
                }

                void statement(const std::string& slot, const StatementPtr& s)
                {
                    const int line = ast::lineOf(s);

                    switch (s->kind())
                    {
                        case AstKind::BlockStatement:
                        {
                            open(slot, "Block");
                            writeInteger("line", line);
                            open("body", "Vector");

                            for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                            {
                                const auto& child = statements.front();

                                if (child and walked(child))
                                    statement("", child);
                            }

                            close();
                            close();
                            return;
                        }

                        case AstKind::ExpressionStatement:
                            open(slot, "Expr");
                            writeInteger("line", line);
                            expression("e", std::static_pointer_cast<ExpressionStatement>(s)->expr);
                            close();
                            return;

                        case AstKind::VariableStatement:
                        {
                            auto v = std::static_pointer_cast<VariableStatement>(s);
                            const std::string key = keyOf(s.get(), line);

                            open(slot, "Var");
                            writeInteger("line", line);
                            writeText("key", key);
                            writeText("type", typeOfLocal(key, line));

                            if (v->type)
                                writeText("spec", v->type->text());

                            if (v->expr)
                                expression("value", v->expr);

                            close();
                            return;
                        }

                        case AstKind::IfStatement:
                        {
                            auto i = std::static_pointer_cast<IfStatement>(s);
                            open(slot, "If");
                            writeInteger("line", line);
                            expression("cond", i->condition);
                            statement("then", i->thenBranch);

                            if (i->elseBranch)
                                statement("else", i->elseBranch);

                            close();
                            return;
                        }

                        case AstKind::WhileStatement:
                        {
                            auto w = std::static_pointer_cast<WhileStatement>(s);
                            open(slot, "While");
                            writeInteger("line", line);
                            expression("cond", w->condition);
                            statement("body", w->body);
                            close();
                            return;
                        }

                        case AstKind::ForStatement:
                        {
                            auto f = std::static_pointer_cast<ForStatement>(s);
                            open(slot, "For");
                            writeInteger("line", line);

                            if (f->initializer)
                                statement("init", f->initializer);

                            if (f->condition)
                                expression("cond", f->condition);

                            if (f->increment)
                                expression("step", f->increment);

                            statement("body", f->body);
                            close();
                            return;
                        }

                        case AstKind::ForInStatement:
                        {
                            auto f = std::static_pointer_cast<ForInStatement>(s);
                            const std::string key = keyOf(s.get(), line);
                            const auto iterable = current->expressions.find(f->iterable.get());

                            open(slot, "ForIn");
                            writeInteger("line", line);
                            writeText("key", key);
                            writeText("type", typeOfLocal(key, line));

                            if (iterable != current->expressions.end() and (iterable->second.kinds & Type::List))
                                writeText("walk", walkOf(*current, *f, natives) == Walk::Stable ? "stable" : "resized");

                            expression("iter", f->iterable);
                            statement("body", f->body);
                            close();
                            return;
                        }

                        case AstKind::ReturnStatement:
                        {
                            auto r = std::static_pointer_cast<ReturnStatement>(s);
                            open(slot, "Return");
                            writeInteger("line", line);

                            if (r->value)
                                expression("value", r->value);

                            close();
                            return;
                        }

                        case AstKind::BreakStatement:
                        case AstKind::ContinueStatement:
                            open(slot, s->kind() == AstKind::BreakStatement ? "Break" : "Continue");
                            writeInteger("line", line);
                            close();
                            return;

                        default:
                            throw Unwritable(line, "a " + s->getType() + " has no typed AST form");
                    }
                }

                std::string typeOfLocal(const std::string& key, int line) const
                {
                    const auto it = current->locals.find(key);

                    if (it == current->locals.end())
                        throw Unwritable(line, "the local '" + key + "' has no type");

                    return it->second.text();
                }

                // ---- Expressions

                void expression(const std::string& slot, const ExprPtr& written)
                {
                    const ExprPtr& e = ast::unwrapParens(written);

                    if (not e)
                        throw Unwritable(0, "an expression missing");

                    const int line = ast::lineOf(e);
                    const auto typed = current->expressions.find(e.get());

                    if (typed == current->expressions.end())
                        throw Unwritable(line, "'" + e->getType() + "' has no type");

                    const std::string t = typed->second.text();

                    auto head = [&](const char* className) {
                        open(slot, className);
                        writeInteger("line", line);
                        writeText("t", t);
                    };

                    switch (e->kind())
                    {
                        case AstKind::Atom:
                        {
                            const ElementType& value = std::static_pointer_cast<Atom>(e)->value;

                            switch (value.type)
                            {
                                case UnionType::BOOL:
                                    head("Bool");
                                    writeBoolean("v", value.get<bool>());
                                    break;

                                case UnionType::INT:
                                    head("Int");
                                    writeInteger("v", value.get<int>());
                                    break;

                                // What VM::elementToValue makes of each: a float widened, a double as it is
                                case UnionType::FLOAT:
                                    head("Float");
                                    writeText("bits", hexBits(static_cast<double>(value.get<float>())));
                                    break;

                                case UnionType::DOUBLE:
                                    head("Float");
                                    writeText("bits", hexBits(value.get<double>()));
                                    break;

                                default:
                                    head("String");
                                    writeText("c", cxxLiteralBody(value.get<std::string>()));
                                    break;
                            }

                            close();
                            return;
                        }

                        case AstKind::NoneAtom:
                            head("None");
                            close();
                            return;

                        case AstKind::Var:
                        {
                            const auto local = current->localKeys.find(e.get());

                            if (local != current->localKeys.end())
                            {
                                head("Local");
                                writeText("key", local->second);
                            }
                            else
                            {
                                head("Global");
                                writeText("name", std::static_pointer_cast<Var>(e)->name.text);
                            }

                            close();
                            return;
                        }

                        case AstKind::Assign:
                        {
                            auto a = std::static_pointer_cast<Assign>(e);
                            const auto local = current->localKeys.find(e.get());

                            if (local != current->localKeys.end())
                            {
                                head("Assign");
                                writeText("key", local->second);
                            }
                            else
                            {
                                head("AssignGlobal");
                                writeText("name", a->name.text);
                            }

                            expression("value", a->expr);
                            close();
                            return;
                        }

                        case AstKind::BinaryExpression:
                        {
                            auto b = std::static_pointer_cast<BinaryExpression>(e);
                            head("Binary");
                            writeText("op", b->op.text);
                            expression("l", b->leftExpr);
                            expression("r", b->rightExpr);
                            close();
                            return;
                        }

                        case AstKind::LogicExpression:
                        {
                            auto l = std::static_pointer_cast<LogicExpression>(e);
                            head("Logic");
                            writeText("op", l->op.type == TokenType::LOGICAND ? "and" : "or");
                            expression("l", l->leftExpr);
                            expression("r", l->rightExpr);
                            close();
                            return;
                        }

                        case AstKind::UnaryExpression:
                        {
                            auto u = std::static_pointer_cast<UnaryExpression>(e);
                            head("Unary");
                            writeText("op", u->op.type == TokenType::NOT ? "!" : "-");
                            expression("e", u->expr);
                            close();
                            return;
                        }

                        case AstKind::PreFixExpression:
                        case AstKind::PostFixExpression:
                        {
                            const ast::IncrementParts step = ast::incrementParts(e);

                            head("Incr");
                            writeText("op", step.increment ? "++" : "--");
                            writeBoolean("post", not step.prefix);

                            const auto local = step.target ? current->localKeys.find(step.target.get()) : current->localKeys.end();

                            if (local != current->localKeys.end())
                                writeText("key", local->second);
                            else
                                writeText("name", step.name->text);

                            close();
                            return;
                        }

                        case AstKind::List:
                        {
                            auto list = std::static_pointer_cast<List>(e);
                            const bool table = list->braceForm or list->hasExplicitKeys;

                            head("List");
                            writeBoolean("table", table);
                            open("items", "Vector");

                            for (auto entries = list->entries; not entries.empty(); entries.pop())
                            {
                                const auto& entry = entries.front();
                                open("", "Item");

                                if (entry.key and (table or entry.explicitKey))
                                    expression("key", entry.key);

                                expression("value", entry.value);
                                close();
                            }

                            close();
                            close();
                            return;
                        }

                        case AstKind::IndexGet:
                        {
                            auto g = std::static_pointer_cast<IndexGet>(e);
                            head("Index");
                            expression("obj", g->object);
                            expression("idx", g->index);
                            close();
                            return;
                        }

                        case AstKind::IndexSet:
                        {
                            auto s = std::static_pointer_cast<IndexSet>(e);
                            head("SetIndex");

                            if (s->compound)
                                writeBoolean("compound", true);

                            if (s->postfix)
                                writeBoolean("postfix", true);

                            expression("obj", s->object);
                            expression("idx", s->index);
                            expression("value", s->value);
                            close();
                            return;
                        }

                        case AstKind::Get:
                        {
                            auto g = std::static_pointer_cast<Get>(e);
                            head("Field");
                            writeText("name", g->name.text);
                            expression("obj", g->object);
                            close();
                            return;
                        }

                        case AstKind::Set:
                        {
                            auto s = std::static_pointer_cast<Set>(e);
                            head("SetField");
                            writeText("name", s->name.text);

                            if (s->compound)
                                writeBoolean("compound", true);

                            if (s->postfix)
                                writeBoolean("postfix", true);

                            expression("obj", s->object);
                            expression("value", s->value);
                            close();
                            return;
                        }

                        case AstKind::CallExpression:
                            call(std::static_pointer_cast<CallExpression>(e), head, line);
                            return;

                        default:
                            throw Unwritable(line, "a " + e->getType() + " has no typed AST form");
                    }
                }

                template <typename Head>
                void call(const std::shared_ptr<CallExpression>& c, Head& head, int line)
                {
                    const CallFact* fact = factOf(*current, c.get());

                    if (not fact)
                        throw Unwritable(line, "a call the typer has no fact of");

                    std::vector<ExprPtr> args;

                    switch (fact->what)
                    {
                        case CallFact::What::ListNative:
                            head("Call");
                            writeText("to", "list");
                            writeText("name", methodName(fact->name));
                            nativeRun(listNativeName(methodName(fact->name)));

                            // The method form normalized: the list first
                            if (c->caller and c->caller->kind() == AstKind::Get)
                                args.push_back(std::static_pointer_cast<Get>(c->caller)->object);
                            break;

                        case CallFact::What::Script:
                            head("Call");
                            writeText("to", "script");
                            writeText("fn", idOf(fact->callee));
                            break;

                        case CallFact::What::Native:
                            head("Call");
                            writeText("to", "native");
                            writeText("name", fact->name);
                            nativeRun(fact->name);
                            break;

                        default:
                            throw Unwritable(line, "a call of '" + fact->name + "' has no typed AST form");
                    }

                    for (auto queue = c->args; not queue.empty(); queue.pop())
                        args.push_back(queue.front());

                    open("args", "Vector");

                    for (const auto& a : args)
                        expression("", a);

                    close();
                    close();
                }
            };

        }

        Walk walkOf(const FunctionTypes& in, const ForInStatement& loop, const NativeFacts& natives)
        {
            std::string walked;
            const ExprPtr& iterable = ast::unwrapParens(loop.iterable);

            if (iterable and iterable->kind() == AstKind::Var)
            {
                const auto it = in.localKeys.find(iterable.get());

                if (it != in.localKeys.end())
                    walked = it->second;
            }

            std::set<const FunctionTypes*> followed;
            return resizes(in, loop.body, walked, followed, natives) ? Walk::Resized : Walk::Stable;
        }

        std::string typedNative(ProgramTypes& types, const FunctionStatement& marked, const std::string& hash)
        {
            const std::vector<const FunctionTypes*> reached = reachedFrom(types.typeOf(marked, {}));

            Writer writer(types, reached);
            writer.native(marked, hash);
            return writer.result();
        }

        std::string hashOf(const std::string& text)
        {
            uint64_t hash = 0xcbf29ce484222325ull;

            for (unsigned char ch : text)
            {
                hash ^= ch;
                hash *= 0x100000001b3ull;
            }

            char out[17];
            std::snprintf(out, sizeof(out), "%016" PRIx64, hash);
            return out;
        }

        std::string typedNativesFile(const std::vector<std::string>& natives)
        {
            std::string body;
            std::set<std::string> written;

            for (const std::string& native : natives)
            {
                if (not written.insert(native).second)
                    continue;

                if (not body.empty())
                    body += ",\n";

                // Each line two levels deeper: the Native sits in natives: Vector, in TypedNatives
                std::istringstream lines(native);
                std::string line;
                bool first = true;

                while (std::getline(lines, line))
                {
                    if (line.empty())
                        continue;

                    body += (first ? "" : "\n") + std::string("\t\t") + line;
                    first = false;
                }
            }

            std::string file = std::string(ARCHIVEVERSION) + "\n";
            file += "typednatives: TypedNatives {\n";
            file += "\tversion: __PGSA int {" + std::to_string(AotVersion) + "},\n";
            file += "\tnatives: Vector {\n";
            file += body.empty() ? "" : body + "\n";
            file += "\t}\n";
            file += "}\n";
            return file;
        }
    }
}
