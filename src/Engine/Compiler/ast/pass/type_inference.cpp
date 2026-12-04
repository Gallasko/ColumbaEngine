#include "stdafx.h"

#include "type_inference.h"

#include "ast_analysis.h"
#include "program_view.h"
#include "../analysis/typer.h"
#include "Compiler/aot/typed_sz.h"

#include "logger.h"

#include "Compiler/vm.h"

#include <functional>
#include <map>
#include <set>

namespace pg
{
    using namespace ast::analysis;

    namespace
    {
        // Where a native fun's problems are told: "<file>:<line>: native fun '<f>': <what>"
        struct Reporter
        {
            std::string file;
            std::string marked;
            std::vector<std::string>& errors;
            std::set<std::string> told;

            void tell(int line, const std::string& what)
            {
                const std::string message = file + ":" + std::to_string(line) + ": native fun '" + marked + "': " + what;

                if (told.insert(message).second)
                    errors.push_back(message);
            }
        };

        // Closures, nested funs, classes: the statements of a body that cannot be compiled
        void findNested(const StatementPtr& s, Reporter& report)
        {
            if (not s)
                return;

            switch (s->kind())
            {
                case AstKind::FunctionStatement:
                case AstKind::ClassStatement:
                    report.tell(ast::lineOf(s), "a closure or nested fun cannot be compiled");
                    return;

                case AstKind::BlockStatement:
                    for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                        findNested(statements.front(), report);
                    return;

                case AstKind::IfStatement:
                {
                    auto i = std::static_pointer_cast<IfStatement>(s);
                    findNested(i->thenBranch, report);
                    findNested(i->elseBranch, report);
                    return;
                }

                case AstKind::WhileStatement:
                    findNested(std::static_pointer_cast<WhileStatement>(s)->body, report);
                    return;

                case AstKind::ForStatement:
                    findNested(std::static_pointer_cast<ForStatement>(s)->body, report);
                    return;

                case AstKind::ForInStatement:
                    findNested(std::static_pointer_cast<ForInStatement>(s)->body, report);
                    return;

                default:
                    return;
            }
        }

        // The line a local is declared on: its `var`, else the function's (a parameter)
        int lineOfLocal(const FunctionStatement& f, const std::string& name)
        {
            int line = static_cast<int>(f.name.line);
            bool found = false;

            std::function<void(const StatementPtr&)> walk = [&](const StatementPtr& s) {
                if (not s or found)
                    return;

                switch (s->kind())
                {
                    case AstKind::VariableStatement:
                        if (std::static_pointer_cast<VariableStatement>(s)->name.text == name)
                        {
                            line = ast::lineOf(s);
                            found = true;
                        }
                        return;

                    case AstKind::BlockStatement:
                        for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                            walk(statements.front());
                        return;

                    case AstKind::IfStatement:
                        walk(std::static_pointer_cast<IfStatement>(s)->thenBranch);
                        walk(std::static_pointer_cast<IfStatement>(s)->elseBranch);
                        return;

                    case AstKind::WhileStatement:
                        walk(std::static_pointer_cast<WhileStatement>(s)->body);
                        return;

                    case AstKind::ForStatement:
                        walk(std::static_pointer_cast<ForStatement>(s)->initializer);
                        walk(std::static_pointer_cast<ForStatement>(s)->body);
                        return;

                    case AstKind::ForInStatement:
                    {
                        auto f = std::static_pointer_cast<ForInStatement>(s);

                        if (f->varName.text == name)
                        {
                            line = static_cast<int>(f->varName.line);
                            found = true;
                            return;
                        }

                        walk(f->body);
                        return;
                    }

                    default:
                        return;
                }
            };

            walk(f.body);

            return line;
        }

        // The direct operands of an expression: a problem made from one of them is told where it was made
        std::vector<const Expression*> operandsOf(const Expression* e)
        {
            switch (e->kind())
            {
                case AstKind::BinaryExpression:
                {
                    auto b = static_cast<const BinaryExpression*>(e);
                    return {b->leftExpr.get(), b->rightExpr.get()};
                }

                case AstKind::LogicExpression:
                {
                    auto l = static_cast<const LogicExpression*>(e);
                    return {l->leftExpr.get(), l->rightExpr.get()};
                }

                case AstKind::UnaryExpression:    return {static_cast<const UnaryExpression*>(e)->expr.get()};
                case AstKind::CompoundAtom:       return {static_cast<const CompoundAtom*>(e)->expr.get()};
                case AstKind::IndexGet:           return {static_cast<const IndexGet*>(e)->object.get()};
                case AstKind::Get:                return {static_cast<const Get*>(e)->object.get()};
                case AstKind::PreFixExpression:   return {static_cast<const PreFixExpression*>(e)->expr.get()};
                case AstKind::PostFixExpression:  return {static_cast<const PostFixExpression*>(e)->expr.get()};
                default:                          return {};
            }
        }

        // One kind (none aside), or none, or nothing yet (code a round never reached): what C++ can hold.
        // A list or table holds its elements boxed whatever they are: a read of one is told where it is made
        bool holdable(const Type& t)
        {
            const uint16_t k = t.kinds & static_cast<uint16_t>(~Type::None);

            return k == 0 or ((k & (k - 1)) == 0 and k != Type::Unknown);
        }

        // What a typed list holds takes what is written: its kinds, none aside, and the same elements
        bool fits(const Type& element, const Type& written)
        {
            const Type w = written.withoutNone();
            const Type e = element.withoutNone();

            if (w.kinds == 0 or (e.kinds & Type::Unknown))
                return true;

            if (w.kinds & ~e.kinds)
                return false;

            if (w.element and e.element)
                return w.element->kinds == 0 or w.element->text() == e.element->text();

            return true;
        }

        // An expression as it is written, for a message (prettyPrint is the AST's debug form)
        std::string describe(const Expression* e)
        {
            if (not e)
                return "";

            switch (e->kind())
            {
                case AstKind::Var:          return static_cast<const Var*>(e)->name.text;
                case AstKind::Atom:         return e->prettyPrint();
                case AstKind::NoneAtom:     return "none";
                case AstKind::CompoundAtom: return "(" + describe(static_cast<const CompoundAtom*>(e)->expr.get()) + ")";
                case AstKind::List:         return static_cast<const List*>(e)->braceForm ? "{...}" : "[...]";
                case AstKind::This:         return "this";

                case AstKind::BinaryExpression:
                {
                    auto b = static_cast<const BinaryExpression*>(e);
                    return describe(b->leftExpr.get()) + " " + b->op.text + " " + describe(b->rightExpr.get());
                }

                case AstKind::LogicExpression:
                {
                    auto l = static_cast<const LogicExpression*>(e);
                    return describe(l->leftExpr.get()) + " " + l->op.text + " " + describe(l->rightExpr.get());
                }

                case AstKind::UnaryExpression:
                {
                    auto u = static_cast<const UnaryExpression*>(e);
                    return u->op.text + describe(u->expr.get());
                }

                case AstKind::Assign:
                {
                    auto a = static_cast<const Assign*>(e);
                    return a->name.text + " = " + describe(a->expr.get());
                }

                case AstKind::IndexGet:
                {
                    auto g = static_cast<const IndexGet*>(e);
                    return describe(g->object.get()) + "[" + describe(g->index.get()) + "]";
                }

                case AstKind::IndexSet:
                {
                    auto g = static_cast<const IndexSet*>(e);
                    return describe(g->object.get()) + "[" + describe(g->index.get()) + "] = " + describe(g->value.get());
                }

                case AstKind::Get:
                {
                    auto g = static_cast<const Get*>(e);
                    return describe(g->object.get()) + "." + g->name.text;
                }

                case AstKind::Set:
                {
                    auto g = static_cast<const Set*>(e);
                    return describe(g->object.get()) + "." + g->name.text + " = " + describe(g->value.get());
                }

                case AstKind::CallExpression:
                {
                    auto c = static_cast<const CallExpression*>(e);
                    std::string args;

                    for (auto queue = c->args; not queue.empty(); queue.pop())
                        args += (args.empty() ? "" : ", ") + describe(queue.front().get());

                    return describe(c->caller.get()) + "(" + args + ")";
                }

                default:
                    return e->prettyPrint();
            }
        }

        // The value a write puts in its list: the last argument of a push or an insert, a set's value
        const Expression* valueWritten(const Expression* write)
        {
            switch (write->kind())
            {
                case AstKind::IndexSet: return static_cast<const IndexSet*>(write)->value.get();
                case AstKind::Set:      return static_cast<const Set*>(write)->value.get();

                case AstKind::CallExpression:
                {
                    auto args = static_cast<const CallExpression*>(write)->args;
                    const Expression* last = write;

                    for (; not args.empty(); args.pop())
                        last = args.front().get();

                    return last;
                }

                default:
                    return write;
            }
        }

        // The line of an expression the types point to (they keep no ownership)
        int lineAt(const Expression* e)
        {
            return ast::lineOf(ExprPtr(ExprPtr(), const_cast<Expression*>(e)));
        }

        // A local's key as the source names it ("x#2" is a second declaration of x)
        std::string nameOf(const std::string& key)
        {
            return key.substr(0, key.find('#'));
        }

        // A read or write of a table's key or field: the C++ reads it where it stands, never through
        // __get / __set, so a program that names a metamethod keeps its natives off tables
        void findTableAccess(const FunctionTypes& types, Reporter& report)
        {
            ast::eachExpr(types.function->body, [&](const ExprPtr& e) {
                const Expression* object = nullptr;

                switch (e->kind())
                {
                    case AstKind::IndexGet: object = static_cast<const IndexGet*>(e.get())->object.get(); break;
                    case AstKind::IndexSet: object = static_cast<const IndexSet*>(e.get())->object.get(); break;
                    case AstKind::Get:      object = static_cast<const Get*>(e.get())->object.get(); break;
                    case AstKind::Set:      object = static_cast<const Set*>(e.get())->object.get(); break;
                    default:                return;
                }

                const auto typed = types.expressions.find(object);

                if (typed != types.expressions.end() and (typed->second.kinds & Type::Table))
                    report.tell(ast::lineOf(e), "a table cannot be read in a native fun when the program names a metamethod");
            });
        }

        // Everything in one specialization that C++ could not be written for, in the order of the design
        void check(const FunctionTypes& types, Reporter& report, bool metamethods)
        {
            const FunctionStatement& f = *types.function;

            if (metamethods)
                findTableAccess(types, report);

            // Closures, nested funs and classes, this
            findNested(f.body, report);

            ast::eachExpr(f.body, [&](const ExprPtr& e) {
                if (e->kind() == AstKind::AnonymousFunction)
                    report.tell(ast::lineOf(e), "a closure or nested fun cannot be compiled");
                else if (e->kind() == AstKind::This)
                    report.tell(ast::lineOf(e), "this cannot be compiled");
            });

            // Calls of values, of what cannot be compiled, of natives with no signature or not these arguments
            std::set<const Expression*> told;

            for (const auto& call : types.calls)
            {
                if (call.what == CallFact::What::Value)
                    report.tell(lineAt(call.call), "a call of a value cannot be compiled");
                else if (call.what == CallFact::What::Unknown or (call.what == CallFact::What::Native and not call.why.empty()))
                    report.tell(lineAt(call.call), "'" + call.name + "' " + call.why);
                else
                    continue;

                told.insert(call.call);
            }

            if (types.recursive)
                report.tell(static_cast<int>(f.name.line), "'" + f.name.text + "' calls itself: give it a return type");

            // Writes into typed lists
            for (const auto& write : types.typedWrites)
            {
                if (not fits(write.element, write.written))
                    report.tell(lineAt(write.at), "'" + describe(valueWritten(write.at)) + "' is " + write.written.withoutNone().text() + " but the list holds " + write.element.withoutNone().text() + ": convert it first");
            }

            // Values of more than one type, or of none known: the locals first
            std::set<std::string> toldLocals;

            for (const auto& [key, type] : types.locals)
            {
                if (holdable(type))
                    continue;

                const auto line = types.localLines.find(key);

                report.tell(line != types.localLines.end() ? line->second : static_cast<int>(f.name.line), "'" + nameOf(key) + "' is " + type.text() + ": give it a specifier");
                toldLocals.insert(nameOf(key));
            }

            // Then where each other value is made: an expression made from one already told is not told again
            std::map<const Expression*, bool> memo;

            std::function<bool(const Expression*)> settled = [&](const Expression* e) -> bool {
                const auto known = memo.find(e);

                if (known != memo.end())
                    return known->second;

                memo[e] = false;

                const auto typed = types.expressions.find(e);

                if (typed == types.expressions.end())
                    return false;

                bool result = false;

                if (told.count(e))
                    result = true;
                else if (e->kind() == AstKind::Var and not types.globalReads.count(e))
                    result = toldLocals.count(static_cast<const Var*>(e)->name.text) > 0;
                else if (e->kind() == AstKind::Assign)
                    result = toldLocals.count(static_cast<const Assign*>(e)->name.text) > 0 or settled(static_cast<const Assign*>(e)->expr.get());
                else if (not holdable(typed->second))
                {
                    bool fromTold = false;

                    for (const Expression* operand : operandsOf(e))
                        fromTold = settled(operand) or fromTold;

                    if (not fromTold)
                        report.tell(lineAt(e), "'" + describe(e) + "' is " + typed->second.text() + ": give it a specifier");

                    result = true;
                }

                memo[e] = result;
                return result;
            };

            for (const auto& [e, type] : types.expressions)
                settled(e);
        }

        // The specializations a native fun runs, through the calls of the last round
        void reachable(const FunctionTypes* from, std::vector<const FunctionTypes*>& out, std::set<const FunctionTypes*>& seen)
        {
            if (not from or not seen.insert(from).second)
                return;

            out.push_back(from);

            for (const auto& call : from->calls)
                if (call.what == CallFact::What::Script)
                    reachable(call.callee, out, seen);
        }
    }

    TypeInferencePass::TypeInferencePass() = default;
    TypeInferencePass::~TypeInferencePass() = default;

    bool TypeInferencePass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        programTypes.reset();

        std::vector<std::shared_ptr<FunctionStatement>> marked;

        for (auto scan = statements; not scan.empty(); scan.pop())
        {
            const auto& s = scan.front();

            if (not s or s->kind() != AstKind::FunctionStatement or not std::static_pointer_cast<FunctionStatement>(s)->isNative)
                continue;

            auto f = std::static_pointer_cast<FunctionStatement>(s);

            // A parameter without a type: the compiler refuses it, saying so (phase 1)
            bool everyParameterTyped = f->parameterTypes.size() == f->parameters.size();

            for (const auto& type : f->parameterTypes)
                everyParameterTyped = everyParameterTyped and type != nullptr;

            if (everyParameterTyped)
                marked.push_back(f);
        }

        if (marked.empty())
            return false;

        typedStatements = statements;
        programTypes = std::make_unique<ProgramTypes>(vm, ast::readProgram(vm, statements), &typedStatements);

        // An imported module's natives are typed while the script compiles: the module is their file
        const std::string file = not vm ? "<script>" : not vm->compilingModule.empty() ? vm->compilingModule
                               : not vm->currentFileName.empty() ? vm->currentFileName : "<script>";

        // Each native fun with what it reaches: the specializations typed while typing it (one reached
        // by an earlier native fun was checked under that one)
        // Each native fun with what it runs (a specialization reached by an earlier one was checked there)
        std::set<const FunctionTypes*> checked;

        for (const auto& f : marked)
        {
            const FunctionTypes& types = programTypes->typeOf(*f, {});

            Reporter report{file, f->name.text, errors, {}};

            // What it returns must be one type too: its specifier says it, or what it returns
            if (not f->returnType and not holdable(types.returns))
                report.tell(static_cast<int>(f->name.line), "'" + f->name.text + "' returns " + types.returns.text() + ": give it a return type");

            const size_t errorsBefore = errors.size();

            std::vector<const FunctionTypes*> runs;
            reachable(&types, runs, checked);

            for (const auto* run : runs)
                check(*run, report, programTypes->program().namesMetamethod);

            if (errors.size() != errorsBefore)
                continue;

            // Clean: its typed AST, for the build to write its C++, and the hash that C++ is found by. What
            // the typed AST has no form for leaves it interpreted, never wrong
            try
            {
                f->nativeHash = aot::hashOf(aot::typedNative(*programTypes, *f));

                if (vm)
                {
                    vm->typedNatives.push_back(aot::typedNative(*programTypes, *f, f->nativeHash));
                    vm->nativeOutcomes.push_back({f->name.text, f->nativeHash, "", static_cast<int>(f->name.line), file});
                }
            }
            catch (const aot::Unwritable& e)
            {
                f->nativeHash.clear();

                if (vm)
                    vm->nativeOutcomes.push_back({f->name.text, "", e.what(), e.line, file});

                LOG_WARNING("TypeInferencePass", file << ":" << e.line << ": native fun '" << f->name.text << "' stays interpreted: " << e.what());
            }
        }

        return false;
    }

    std::vector<std::string> TypeInferencePass::takeErrors()
    {
        std::vector<std::string> taken;
        taken.swap(errors);
        return taken;
    }
}
