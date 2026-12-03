#include "stdafx.h"

#include "typer.h"
#include "native_facts.h"

#include "../pass/program_view.h"
#include "../pass/ast_analysis.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"
#include "Interpreter/typespec.h"
#include "Compiler/vm.h"

#include <set>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            namespace
            {
                // Rounds a loop (or the whole body, for its sites) is walked at most before what still
                // changes is unknown
                constexpr int MaxRounds = 8;

                struct Local
                {
                    Type type;
                    bool specified = false;  // `name: type`: whatever it is given, it holds its specifier's type
                    Type declared;           // that type, when specified
                    std::string key;         // its entry in FunctionTypes::locals: the name, "name#2" for a second declaration
                };

                using Scope = std::map<std::string, Local>;

                struct Env
                {
                    std::vector<Scope> scopes;
                    bool live = true;  // false past a return, a break or a continue, until a join

                    Local* find(const std::string& name)
                    {
                        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it)
                        {
                            auto found = it->find(name);

                            if (found != it->end())
                                return &found->second;
                        }

                        return nullptr;
                    }

                    bool operator==(const Env& other) const
                    {
                        if (live != other.live or scopes.size() != other.scopes.size())
                            return false;

                        for (size_t i = 0; i < scopes.size(); ++i)
                        {
                            if (scopes[i].size() != other.scopes[i].size())
                                return false;

                            for (const auto& [name, local] : scopes[i])
                            {
                                auto it = other.scopes[i].find(name);

                                if (it == other.scopes[i].end() or it->second.type != local.type)
                                    return false;
                            }
                        }

                        return true;
                    }
                };

                // Two envs that reach one point: a dead one adds nothing
                Env join(const Env& a, const Env& b)
                {
                    if (not a.live)
                        return b;

                    if (not b.live)
                        return a;

                    Env out = a;

                    for (size_t i = 0; i < out.scopes.size() and i < b.scopes.size(); ++i)
                    {
                        for (const auto& [name, local] : b.scopes[i])
                        {
                            auto it = out.scopes[i].find(name);

                            if (it == out.scopes[i].end())
                                out.scopes[i][name] = local;
                            else
                                it->second.type = it->second.type.join(local.type);
                        }
                    }

                    return out;
                }

                struct Loop
                {
                    std::vector<Env> breaks;
                    std::vector<Env> continues;
                };

                bool isListMethod(const std::string& name, const char* method)
                {
                    return name == method or name == std::string("__") + method;
                }

                class FunctionTyper
                {
                public:
                    FunctionTyper(ProgramTypes& program, FunctionTypes& out) : program(program), out(out) {}

                    void run(const FunctionStatement& f)
                    {
                        const TypeSpecPtr returnSpec = f.returnType;

                        // The sites settle over whole walks: a push late in the body reaches a read early
                        for (int round = 0; round < MaxRounds; ++round)
                        {
                            const auto sitesBefore = out.sites;
                            const Type returnsBefore = returns;

                            env = Env{};
                            env.scopes.emplace_back();

                            size_t index = 0;

                            for (auto params = f.parameters; not params.empty(); params.pop(), ++index)
                            {
                                const auto& p = params.front();

                                if (not p or p->kind() != AstKind::Var)
                                    continue;

                                const std::string name = std::static_pointer_cast<Var>(p)->name.text;
                                const TypeSpecPtr spec = index < f.parameterTypes.size() ? f.parameterTypes[index] : nullptr;

                                const Type type = spec ? Type::fromSpec(*spec) : (index < out.parameters.size() ? out.parameters[index] : Type::of(Type::Unknown));

                                if (index >= out.parameters.size())
                                    out.parameters.push_back(type);
                                else
                                    out.parameters[index] = type;

                                declare(name, type, spec != nullptr, p.get(), static_cast<int>(f.name.line));
                                record(p.get(), type);
                            }

                            statement(f.body);

                            // Falling off the end gives none
                            if (env.live)
                                returns = returns.join(Type::of(Type::None));

                            if (out.sites == sitesBefore and returns == returnsBefore)
                                break;

                            // Still changing at the last round: any site may still change (a chain longer
                            // than the rounds reaches the ones not changed yet), so none is known
                            if (round == MaxRounds - 1)
                            {
                                for (uint32_t site = 0; site < out.sites.size(); ++site)
                                    escaped.insert(site);

                                returns = Type::of(Type::Unknown);
                            }
                        }

                        out.returns = returnSpec ? Type::fromSpec(*returnSpec) : returns;
                        resolveAll();
                    }

                private:
                    ProgramTypes& program;
                    FunctionTypes& out;

                    Env env;
                    Type returns;
                    std::vector<Loop> loops;

                    std::unordered_map<const void*, uint32_t> siteOf;  // A literal's site id, the same each round
                    std::set<uint32_t> escaped;

                    std::unordered_map<const void*, std::string> keyOfDeclaration;  // A declaration's key in out.locals
                    std::map<std::string, int> declarationsOf;                     // How many declarations of a name

                    // ---- Facts

                    void record(const Expression* e, const Type& t)
                    {
                        auto& known = out.expressions[e];
                        known = known.join(t);
                    }

                    void note(const std::string& name, const Type& t)
                    {
                        auto& known = out.locals[name];
                        known = known.join(t);
                    }

                    // ---- Sites

                    // What an element of a list or table is, its sites' elements and its own
                    Type elementOf(const Type& container)
                    {
                        Type element = container.element ? *container.element : Type();

                        for (uint32_t site : container.sites)
                            element = element.join(escaped.count(site) ? Type::of(Type::Unknown) : out.sites[site]);

                        return element;
                    }

                    void writeInto(const Type& container, const Type& value, const Expression* at)
                    {
                        // Into a list or table a specifier typed: what is written must already be its type
                        // (TypeInferencePass checks it)
                        if (at and container.element and container.sites.empty())
                            typedWrite(at, *container.element, value);

                        for (uint32_t site : container.sites)
                        {
                            if (not escaped.count(site))
                                out.sites[site] = out.sites[site].join(value);
                        }

                        // Stored where this function does not follow: what it holds is reached from there
                        if (container.sites.empty() or (container.kinds & Type::Unknown))
                            escape(value);
                    }

                    void typedWrite(const Expression* at, const Type& element, const Type& written)
                    {
                        for (auto& w : out.typedWrites)
                        {
                            if (w.at == at)
                            {
                                w.written = w.written.join(written);
                                return;
                            }
                        }

                        out.typedWrites.push_back(TypedWrite{at, element, written});
                    }

                    // The last round's word wins: a call seen first before what it is given was known
                    void callFact(const CallExpression* c, CallFact::What what, const std::string& name, const std::string& why = "", const FunctionTypes* callee = nullptr)
                    {
                        for (auto& f : out.calls)
                        {
                            if (f.call == c)
                            {
                                f = CallFact{c, what, name, why, callee};
                                return;
                            }
                        }

                        out.calls.push_back(CallFact{c, what, name, why, callee});
                    }

                    void escape(const Type& value)
                    {
                        for (uint32_t site : value.sites)
                        {
                            if (escaped.insert(site).second)
                                escape(out.sites[site]);
                        }

                        if (value.element)
                            escape(*value.element);
                    }

                    // A type with its sites' elements written in, for the facts kept
                    Type resolved(const Type& t, int depth = 0)
                    {
                        if (depth > 3)
                            return Type::of(Type::Unknown);

                        Type out_ = t;

                        if (not t.sites.empty() or t.element)
                        {
                            Type element = elementOf(t);
                            out_.element = std::make_shared<Type>(resolved(element, depth + 1));
                            out_.sites.clear();
                        }

                        return out_;
                    }

                    void resolveAll()
                    {
                        for (auto& [e, t] : out.expressions)
                            t = resolved(t);

                        for (auto& [name, t] : out.locals)
                            t = resolved(t);

                        for (auto& t : out.parameters)
                            t = resolved(t);

                        out.returns = resolved(out.returns);

                        for (uint32_t site = 0; site < out.sites.size(); ++site)
                            out.sites[site] = escaped.count(site) ? Type::of(Type::Unknown) : resolved(out.sites[site]);
                    }

                    // ---- Locals

                    // A local declared by `by` (its statement or its parameter), on `line`: keyed apart from
                    // any other declaration of the name, the same key every round
                    void declare(const std::string& name, const Type& t, bool specified, const void* by, int line)
                    {
                        auto known = keyOfDeclaration.find(by);

                        if (known == keyOfDeclaration.end())
                        {
                            const int seen = ++declarationsOf[name];
                            known = keyOfDeclaration.emplace(by, seen == 1 ? name : name + "#" + std::to_string(seen)).first;
                            out.localLines[known->second] = line;
                        }

                        Local local;
                        local.type = t;
                        local.specified = specified;
                        local.declared = specified ? t : Type();
                        local.key = known->second;

                        env.scopes.back()[name] = local;
                        note(local.key, t);
                        out.localKeys[by] = local.key;
                    }

                    // What a name is given: a local takes it (its specifier's type when it has one); a
                    // global holds it where this function does not follow
                    Type assign(const std::string& name, const Type& value)
                    {
                        if (Local* local = env.find(name))
                        {
                            if (local->specified)
                            {
                                // Converted: its specifier's type, whatever narrowing said before; a list
                                // converted where it stands holds the specifier's elements
                                if (local->declared.element)
                                    writeInto(value, *local->declared.element, nullptr);

                                local->type = local->declared;
                            }
                            else
                                local->type = value;

                            note(local->key, local->type);
                            return local->type;
                        }

                        escape(value);
                        return value;
                    }

                    // ---- Expressions

                    static uint16_t numeric(const Type& t) { return t.kinds & (Type::Int | Type::Float); }

                    static Type typeOfElement(UnionType type)
                    {
                        switch (type)
                        {
                            case UnionType::INT:
                            case UnionType::SIZE_T: return Type::of(Type::Int);
                            case UnionType::FLOAT:
                            case UnionType::DOUBLE: return Type::of(Type::Float);
                            case UnionType::BOOL:   return Type::of(Type::Bool);
                            case UnionType::STRING: return Type::of(Type::String);
                        }

                        return Type::of(Type::Unknown);
                    }

                    Type arithmetic(TokenType op, const Type& left, const Type& right)
                    {
                        const Type a = left.withoutNone();
                        const Type b = right.withoutNone();

                        // The first round of a loop: what is not known yet adds nothing
                        if (a.kinds == 0 or b.kinds == 0)
                            return Type();

                        if ((a.kinds | b.kinds) & Type::Unknown)
                            return Type::of(Type::Unknown);

                        uint16_t kinds = 0;

                        if ((a.kinds & Type::Int) and (b.kinds & Type::Int))
                            kinds |= Type::Int;

                        if (numeric(a) and numeric(b) and ((a.kinds | b.kinds) & Type::Float))
                            kinds |= Type::Float;

                        if (op == TokenType::PLUS and (a.kinds & Type::String) and (b.kinds & Type::String))
                            kinds |= Type::String;

                        // Anything else (a string and a number, a list...) is what the VM's helper makes of it
                        const uint16_t covered = Type::Int | Type::Float | (op == TokenType::PLUS ? Type::String : 0);

                        if ((a.kinds & ~covered) or (b.kinds & ~covered) or (op == TokenType::PLUS and ((a.kinds & Type::String) != (b.kinds & Type::String))))
                            kinds |= Type::Unknown;

                        return Type::of(kinds);
                    }

                    Type expression(const ExprPtr& e)
                    {
                        if (not e)
                            return Type::of(Type::None);

                        const Type t = typeOf(e);
                        record(e.get(), t);
                        return t;
                    }

                    Type typeOf(const ExprPtr& e)
                    {
                        switch (e->kind())
                        {
                            case AstKind::Atom:
                                return typeOfElement(std::static_pointer_cast<Atom>(e)->value.type);

                            case AstKind::NoneAtom:
                                return Type::of(Type::None);

                            case AstKind::CompoundAtom:
                                return expression(std::static_pointer_cast<CompoundAtom>(e)->expr);

                            case AstKind::Var:
                            {
                                if (Local* local = env.find(std::static_pointer_cast<Var>(e)->name.text))
                                {
                                    out.localKeys[e.get()] = local->key;
                                    return local->type;
                                }

                                out.globalReads.insert(e.get());
                                return global(std::static_pointer_cast<Var>(e)->name.text);
                            }

                            case AstKind::Assign:
                            {
                                auto a = std::static_pointer_cast<Assign>(e);

                                if (Local* local = env.find(a->name.text))
                                    out.localKeys[e.get()] = local->key;

                                return assign(a->name.text, expression(a->expr));
                            }

                            case AstKind::BinaryExpression:
                            {
                                auto b = std::static_pointer_cast<BinaryExpression>(e);
                                const Type left = expression(b->leftExpr);
                                const Type right = expression(b->rightExpr);

                                switch (b->op.type)
                                {
                                    case TokenType::PLUS:
                                    case TokenType::MINUS:
                                    case TokenType::STAR:
                                    case TokenType::SLASH:
                                    case TokenType::MOD:
                                        return arithmetic(b->op.type, left, right);

                                    default:
                                        return Type::of(Type::Bool);  // == != < <= > >=
                                }
                            }

                            case AstKind::LogicExpression:
                            {
                                auto l = std::static_pointer_cast<LogicExpression>(e);
                                const Type left = expression(l->leftExpr);
                                const Type right = expression(l->rightExpr);
                                return left.join(right);
                            }

                            case AstKind::UnaryExpression:
                            {
                                auto u = std::static_pointer_cast<UnaryExpression>(e);
                                const Type operand = expression(u->expr);

                                if (u->op.type == TokenType::NOT)
                                    return Type::of(Type::Bool);

                                const Type value = operand.withoutNone();

                                if (value.kinds == 0)
                                    return Type();

                                return (value.kinds & ~(Type::Int | Type::Float)) ? Type::of(Type::Unknown) : Type::of(numeric(value));
                            }

                            case AstKind::PreFixExpression:
                            case AstKind::PostFixExpression:
                            {
                                const bool pre = e->kind() == AstKind::PreFixExpression;
                                const ExprPtr target = pre ? std::static_pointer_cast<PreFixExpression>(e)->expr : std::static_pointer_cast<PostFixExpression>(e)->expr;
                                const Token& name = pre ? std::static_pointer_cast<PreFixExpression>(e)->name : std::static_pointer_cast<PostFixExpression>(e)->name;

                                if (target)
                                    return expression(target);

                                if (Local* local = env.find(name.text))
                                    return local->type;

                                return global(name.text);
                            }

                            case AstKind::List:
                                return literal(std::static_pointer_cast<List>(e));

                            case AstKind::IndexGet:
                            {
                                auto g = std::static_pointer_cast<IndexGet>(e);
                                const Type object = expression(g->object);
                                expression(g->index);
                                return readOf(object);
                            }

                            case AstKind::IndexSet:
                            {
                                auto s = std::static_pointer_cast<IndexSet>(e);
                                const Type object = expression(s->object);
                                expression(s->index);
                                const Type value = expression(s->value);
                                writeInto(object, value, e.get());
                                return value;
                            }

                            case AstKind::Get:
                            {
                                auto g = std::static_pointer_cast<Get>(e);
                                const Type object = expression(g->object);

                                // A field of a table: one of its values
                                return (object.kinds & Type::Table) and not (object.kinds & ~(Type::Table | Type::None)) ? elementOf(object).join(Type::of(Type::None)) : Type::of(Type::Unknown);
                            }

                            case AstKind::Set:
                            {
                                auto s = std::static_pointer_cast<Set>(e);
                                const Type object = expression(s->object);
                                const Type value = expression(s->value);
                                writeInto(object, value, e.get());
                                return value;
                            }

                            case AstKind::CallExpression:
                                return call(std::static_pointer_cast<CallExpression>(e));

                            case AstKind::AnonymousFunction:
                                return Type::of(Type::Function);

                            default:
                                return Type::of(Type::Unknown);  // this
                        }
                    }

                    // A read `x[i]`: an element, or none past the end
                    Type readOf(const Type& object)
                    {
                        const Type value = object.withoutNone();

                        if (value.kinds == 0)
                            return Type();

                        Type out_;

                        if (value.kinds & (Type::List | Type::Table))
                            out_ = out_.join(elementOf(value)).join(Type::of(Type::None));

                        if (value.kinds & Type::String)
                            out_ = out_.join(Type::of(Type::String | Type::None));

                        if (value.kinds & ~(Type::List | Type::Table | Type::String))
                            out_ = out_.join(Type::of(Type::Unknown));

                        return out_;
                    }

                    Type literal(const std::shared_ptr<List>& list)
                    {
                        auto it = siteOf.find(list.get());

                        if (it == siteOf.end())
                        {
                            it = siteOf.emplace(list.get(), static_cast<uint32_t>(out.sites.size())).first;
                            out.sites.emplace_back();
                        }

                        const uint32_t site = it->second;

                        Type t = Type::of(list->braceForm or list->hasExplicitKeys ? Type::Table : Type::List);
                        t.sites = {site};

                        for (auto entries = list->entries; not entries.empty(); entries.pop())
                        {
                            const auto& entry = entries.front();

                            if (entry.key)
                                expression(entry.key);

                            writeInto(t, expression(entry.value), nullptr);
                        }

                        return t;
                    }

                    // A global read: a top-level const of a literal, or a native variable (PI), has its
                    // value's type; any other global may change anywhere: unknown
                    Type global(const std::string& name)
                    {
                        if (const Type* known = program.constType(name))
                            return *known;

                        const auto& view = program.program();

                        if (view.poisoned.count(name) or view.defined.count(name) or not program.vm())
                            return Type::of(Type::Unknown);

                        for (const auto& [module, data] : program.vm()->nativeModules)
                        {
                            const auto it = data.variables.find(name);

                            if (it != data.variables.end())
                                return typeOfElement(it->second.type);
                        }

                        // A global the host defined may be written by any script: unknown
                        return Type::of(Type::Unknown);
                    }

                    // A parameter of a signature takes the argument: its kinds (none aside) fit, a float takes an int
                    static bool accepts(const Type& parameter, const Type& argument)
                    {
                        if (parameter.kinds & Type::Unknown)
                            return true;

                        const uint16_t given = argument.withoutNone().kinds;

                        if (given == 0)
                            return true;

                        const uint16_t allowed = parameter.kinds | ((parameter.kinds & Type::Float) ? Type::Int : 0);

                        return (given & ~allowed) == 0;
                    }

                    // A list given to a script function: a list of its elements (the callee does not see the site)
                    Type passed(const Type& t)
                    {
                        return t.sites.empty() ? t : resolved(t);
                    }

                    // push, insert, pop, removeAt, len on a list: what they give, the list not escaping
                    std::optional<Type> listNative(const std::string& name, const Type& list, const std::vector<Type>& rest, const Expression* at)
                    {
                        // Both give the list back
                        if (name == "push" and rest.size() == 1)
                        {
                            writeInto(list, rest[0], at);
                            return list;
                        }

                        if (name == "insert" and rest.size() == 2)
                        {
                            writeInto(list, rest[1], at);
                            return list;
                        }

                        if ((name == "pop" and rest.empty()) or (name == "removeAt" and rest.size() == 1))
                            return elementOf(list.withoutNone()).join(Type::of(Type::None));

                        if (name == "len" and rest.empty())
                            return Type::of(Type::Int);

                        return std::nullopt;
                    }

                    Type call(const std::shared_ptr<CallExpression>& c)
                    {
                        std::vector<ExprPtr> args;

                        for (auto queue = c->args; not queue.empty(); queue.pop())
                            args.push_back(queue.front());

                        // The method form `xs.push(v)`: a list's, else a call of what the field holds
                        if (c->caller and c->caller->kind() == AstKind::Get)
                        {
                            auto get = std::static_pointer_cast<Get>(c->caller);
                            const Type object = expression(get->object);

                            std::vector<Type> rest;

                            for (const auto& a : args)
                                rest.push_back(expression(a));

                            record(c->caller.get(), Type::of(Type::Function));

                            const bool aList = (object.kinds & Type::List) and not (object.kinds & ~(Type::List | Type::None));

                            if (aList)
                            {
                                if (auto given = listNative(get->name.text, object, rest, c.get()))
                                {
                                    callFact(c.get(), CallFact::What::ListNative, get->name.text);
                                    return *given;
                                }
                            }

                            callFact(c.get(), CallFact::What::Value, get->name.text);

                            for (const auto& r : rest)
                                escape(r);

                            return Type::of(Type::Unknown);
                        }

                        const bool named = c->caller and c->caller->kind() == AstKind::Var;
                        const std::string name = named ? std::static_pointer_cast<Var>(c->caller)->name.text : "";

                        std::vector<Type> given;

                        for (const auto& a : args)
                            given.push_back(expression(a));

                        // A local, a field, anything not a name: a call of a value
                        if (not named or env.find(name))
                        {
                            if (c->caller)
                                expression(c->caller);

                            callFact(c.get(), CallFact::What::Value, name);

                            for (const auto& g : given)
                                escape(g);

                            return Type::of(Type::Unknown);
                        }

                        record(c->caller.get(), Type::of(Type::Function));

                        const auto& view = program.program();

                        // A script function: compiled along when defined once and never written
                        if (view.defined.count(name))
                        {
                            const auto fn = view.functions.find(name);

                            if (view.defined.at(name) != 1 or view.poisoned.count(name) or fn == view.functions.end())
                            {
                                callFact(c.get(), CallFact::What::Unknown, name, "is not a function it can compile");

                                for (const auto& g : given)
                                    escape(g);

                                return Type::of(Type::Unknown);
                            }

                            std::vector<Type> parameters;

                            for (const auto& g : given)
                            {
                                // What it is given is not known yet (a loop's first round): wait for it
                                if (g.kinds == 0)
                                {
                                    callFact(c.get(), CallFact::What::Script, name);
                                    return Type();
                                }

                                parameters.push_back(passed(g));
                            }

                            const FunctionStatement& callee = *fn->second;

                            // A list of this function given away: the callee may keep it, or convert it in
                            // place (a `[T]` parameter), so what it holds is not known here from then on
                            for (const auto& g : given)
                                escape(g);

                            if (FunctionTypes* running = program.typing(callee, parameters))
                            {
                                callFact(c.get(), CallFact::What::Script, name, "", running);

                                if (callee.returnType)
                                    return Type::fromSpec(*callee.returnType);

                                running->recursive = true;
                                return Type::of(Type::Unknown);
                            }

                            const FunctionTypes& typed = program.typeOf(callee, parameters);
                            callFact(c.get(), CallFact::What::Script, name, "", &typed);
                            return typed.returns;
                        }

                        // A native's name given something else somewhere: what it calls is not known
                        if (view.poisoned.count(name))
                        {
                            callFact(c.get(), CallFact::What::Unknown, name, "is not a function it can compile");

                            for (const auto& g : given)
                                escape(g);

                            return Type::of(Type::Unknown);
                        }

                        // push(xs, v), __push(xs, v) and the other list natives
                        const std::string plain = name.rfind("__", 0) == 0 ? name.substr(2) : name;

                        if (not given.empty() and (plain == "push" or plain == "insert" or plain == "pop" or plain == "removeAt" or plain == "len"))
                        {
                            const Type list = given.front();

                            if ((list.kinds & Type::List) and not (list.kinds & ~(Type::List | Type::None)))
                            {
                                const std::vector<Type> rest(given.begin() + 1, given.end());

                                if (auto result = listNative(plain, list, rest, c.get()))
                                {
                                    callFact(c.get(), CallFact::What::ListNative, name);
                                    return *result;
                                }
                            }
                        }

                        // A native, by its signature
                        const NativeSignature* signature = program.signatureOf(name);

                        for (const auto& g : given)
                            escape(g);

                        if (not signature)
                        {
                            callFact(c.get(), CallFact::What::Unknown, name, "has no signature");
                            return Type::of(Type::Unknown);
                        }

                        for (const auto& overload : signature->overloads)
                        {
                            const size_t count = overload.parameters.size();

                            // A variadic overload's last parameter takes any number of arguments, none too
                            if (overload.variadic ? given.size() + 1 < count : given.size() != count)
                                continue;

                            bool fits = true;

                            for (size_t i = 0; i < given.size() and fits; ++i)
                                fits = accepts(overload.parameters[std::min(i, count - 1)], given[i]);

                            if (fits)
                            {
                                callFact(c.get(), CallFact::What::Native, name);
                                return overload.result;
                            }
                        }

                        std::string types;

                        for (const auto& g : given)
                            types += (types.empty() ? "" : ", ") + g.text();

                        callFact(c.get(), CallFact::What::Native, name, "does not take (" + types + ")");
                        return Type::of(Type::Unknown);
                    }

                    // ---- Statements

                    void statement(const StatementPtr& s)
                    {
                        if (not s or not env.live)
                            return;

                        switch (s->kind())
                        {
                            case AstKind::ExpressionStatement:
                                expression(std::static_pointer_cast<ExpressionStatement>(s)->expr);
                                return;

                            case AstKind::DPrintStatement:
                                return;

                            case AstKind::VariableStatement:
                            {
                                auto v = std::static_pointer_cast<VariableStatement>(s);
                                const Type value = v->expr ? expression(v->expr) : Type::of(Type::Int);

                                if (v->type)
                                {
                                    const Type spec = Type::fromSpec(*v->type);

                                    // A list converted where it stands holds the specifier's elements
                                    if (spec.element)
                                        writeInto(value, *spec.element, nullptr);

                                    declare(v->name.text, spec, true, s.get(), ast::lineOf(s));
                                }
                                else
                                    declare(v->name.text, value, false, s.get(), ast::lineOf(s));

                                return;
                            }

                            case AstKind::BlockStatement:
                            {
                                env.scopes.emplace_back();

                                for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements; not statements.empty(); statements.pop())
                                    statement(statements.front());

                                if (not env.scopes.empty())
                                    env.scopes.pop_back();

                                return;
                            }

                            case AstKind::IfStatement:
                            {
                                auto i = std::static_pointer_cast<IfStatement>(s);
                                expression(i->condition);

                                Env before = env;

                                narrow(i->condition, true);
                                statement(i->thenBranch);
                                Env afterThen = env;

                                env = before;
                                narrow(i->condition, false);
                                statement(i->elseBranch);

                                env = join(afterThen, env);
                                return;
                            }

                            case AstKind::WhileStatement:
                            {
                                auto w = std::static_pointer_cast<WhileStatement>(s);
                                loop(w->condition, w->body, nullptr, nullptr);
                                return;
                            }

                            case AstKind::ForStatement:
                            {
                                auto f = std::static_pointer_cast<ForStatement>(s);

                                env.scopes.emplace_back();
                                statement(f->initializer);
                                loop(f->condition, f->body, f->increment, nullptr);
                                env.scopes.pop_back();
                                return;
                            }

                            case AstKind::ForInStatement:
                            {
                                auto f = std::static_pointer_cast<ForInStatement>(s);
                                loop(nullptr, f->body, nullptr, f.get());
                                return;
                            }

                            case AstKind::ReturnStatement:
                            {
                                auto r = std::static_pointer_cast<ReturnStatement>(s);
                                returns = returns.join(r->value ? expression(r->value) : Type::of(Type::None));
                                env.live = false;
                                return;
                            }

                            case AstKind::BreakStatement:
                            case AstKind::ContinueStatement:
                            {
                                if (not loops.empty())
                                    (s->kind() == AstKind::BreakStatement ? loops.back().breaks : loops.back().continues).push_back(env);

                                env.live = false;
                                return;
                            }

                            default:
                                return;  // a nested fun, a class, an import: not followed here
                        }
                    }

                    // `x != none` / `x == none`: in the branch where x cannot be none it is without it,
                    // in the other it is none
                    void narrow(const ExprPtr& condition, bool holds)
                    {
                        if (not condition or condition->kind() != AstKind::BinaryExpression)
                            return;

                        auto b = std::static_pointer_cast<BinaryExpression>(condition);

                        if (b->op.type != TokenType::NOTEQUAL and b->op.type != TokenType::EQUALEQUAL)
                            return;

                        ExprPtr named;

                        if (b->leftExpr->kind() == AstKind::Var and b->rightExpr->kind() == AstKind::NoneAtom)
                            named = b->leftExpr;
                        else if (b->rightExpr->kind() == AstKind::Var and b->leftExpr->kind() == AstKind::NoneAtom)
                            named = b->rightExpr;
                        else
                            return;

                        Local* local = env.find(std::static_pointer_cast<Var>(named)->name.text);

                        if (not local)
                            return;

                        // Not none where `!=` holds or `==` does not
                        const bool notNone = (b->op.type == TokenType::NOTEQUAL) == holds;

                        local->type = notNone ? local->type.withoutNone() : Type::of(Type::None);
                    }

                    void loop(const ExprPtr& condition, const StatementPtr& body, const ExprPtr& increment, const ForInStatement* forIn)
                    {
                        Env header = env;
                        Env previous = header;
                        std::vector<Env> breaks;

                        for (int round = 0; round < MaxRounds; ++round)
                        {
                            env = header;

                            if (condition)
                                expression(condition);

                            loops.emplace_back();

                            if (forIn)
                            {
                                const Type iterable = expression(forIn->iterable).withoutNone();
                                Type element;

                                // A list gives its elements as they are (none among them), a table its keys,
                                // a string its characters
                                if (iterable.kinds & Type::List)
                                    element = element.join(elementOf(iterable));

                                if (iterable.kinds & Type::Table)
                                    element = element.join(Type::of(Type::Int | Type::String));

                                if (iterable.kinds & Type::String)
                                    element = element.join(Type::of(Type::String));

                                if (iterable.kinds & ~(Type::List | Type::Table | Type::String))
                                    element = Type::of(Type::Unknown);

                                env.scopes.emplace_back();
                                declare(forIn->varName.text, element, false, forIn, static_cast<int>(forIn->varName.line));
                            }

                            statement(body);

                            if (forIn and env.live and not env.scopes.empty())
                                env.scopes.pop_back();

                            Loop done = std::move(loops.back());
                            loops.pop_back();

                            for (auto& c : done.continues)
                            {
                                if (forIn and not c.scopes.empty())
                                    c.scopes.pop_back();

                                env = join(env, c);
                            }

                            if (increment and env.live)
                                expression(increment);

                            for (auto& b : done.breaks)
                            {
                                if (forIn and not b.scopes.empty())
                                    b.scopes.pop_back();

                                breaks.push_back(b);
                            }

                            Env next = join(header, env);
                            next.live = true;

                            previous = header;

                            if (next == header)
                                break;

                            header = next;

                            // Still changing at the last round: what changes is unknown
                            if (round == MaxRounds - 1)
                                widen(header, previous);
                        }

                        env = header;

                        for (const auto& b : breaks)
                            env = join(env, b);
                    }

                    void widen(Env& header, const Env& previous)
                    {
                        for (size_t i = 0; i < header.scopes.size() and i < previous.scopes.size(); ++i)
                        {
                            for (auto& [name, local] : header.scopes[i])
                            {
                                auto it = previous.scopes[i].find(name);

                                if (it != previous.scopes[i].end() and it->second.type != local.type)
                                {
                                    local.type = Type::of(Type::Unknown);
                                    note(name, local.type);
                                }
                            }
                        }
                    }
                };

                // What each parameter is for this call: its specifier's type, else what it is given, else unknown
                std::vector<Type> effective(const FunctionStatement& f, const std::vector<Type>& given)
                {
                    std::vector<Type> out;
                    size_t index = 0;

                    for (auto params = f.parameters; not params.empty(); params.pop(), ++index)
                    {
                        const TypeSpecPtr spec = index < f.parameterTypes.size() ? f.parameterTypes[index] : nullptr;

                        out.push_back(spec ? Type::fromSpec(*spec) : index < given.size() ? given[index] : Type::of(Type::Unknown));
                    }

                    return out;
                }

                std::string keyOf(const std::vector<Type>& parameters)
                {
                    std::string key;

                    for (const auto& p : parameters)
                        key += p.text() + ",";

                    return key;
                }
            }

            ProgramTypes::ProgramTypes(VM* vm, const ProgramView& program, const std::queue<std::shared_ptr<Statement>>* statements) : vmPtr(vm), view(std::make_unique<ProgramView>(program))
            {
                if (not statements)
                    return;

                // A name the file assigns anywhere, or declares more than once at its top, may hold
                // another value than its first
                std::map<std::string, int> declarations;
                std::set<std::string> written;

                for (auto scan = *statements; not scan.empty(); scan.pop())
                {
                    const auto& s = scan.front();

                    if (s and s->kind() == AstKind::VariableStatement)
                        ++declarations[std::static_pointer_cast<VariableStatement>(s)->name.text];

                    ast::eachExpr(s, [&written](const ExprPtr& e) {
                        if (e->kind() == AstKind::Assign)
                            written.insert(std::static_pointer_cast<Assign>(e)->name.text);
                        else if (e->kind() == AstKind::PreFixExpression)
                            written.insert(std::static_pointer_cast<PreFixExpression>(e)->name.text);
                        else if (e->kind() == AstKind::PostFixExpression)
                            written.insert(std::static_pointer_cast<PostFixExpression>(e)->name.text);
                    }, true);
                }

                // A top-level `const NAME = <literal>` nothing else writes
                for (auto scan = *statements; not scan.empty(); scan.pop())
                {
                    const auto& s = scan.front();

                    if (not s or s->kind() != AstKind::VariableStatement)
                        continue;

                    auto v = std::static_pointer_cast<VariableStatement>(s);

                    // Written `const`, or a `var` ProgramConstsPass proved one (at O3 only: an optimization
                    // only O3 has is fine as long as it is sound, user 2026-12-01)
                    if (v->isConst and v->expr and v->expr->kind() == AstKind::Atom and declarations[v->name.text] == 1 and not written.count(v->name.text))
                    {
                        Type t;

                        switch (std::static_pointer_cast<Atom>(v->expr)->value.type)
                        {
                            case UnionType::INT:
                            case UnionType::SIZE_T: t = Type::of(Type::Int); break;
                            case UnionType::FLOAT:
                            case UnionType::DOUBLE: t = Type::of(Type::Float); break;
                            case UnionType::BOOL:   t = Type::of(Type::Bool); break;
                            case UnionType::STRING: t = Type::of(Type::String); break;
                        }

                        consts[v->name.text] = v->type ? Type::fromSpec(*v->type) : t;
                    }
                }
            }

            FunctionTypes* ProgramTypes::typing(const FunctionStatement& f, const std::vector<Type>& parameters)
            {
                const auto key = std::make_pair(&f, keyOf(effective(f, parameters)));

                if (not inProgress.count(key))
                    return nullptr;

                return typed.at(key).get();
            }

            const Type* ProgramTypes::constType(const std::string& name) const
            {
                const auto it = consts.find(name);

                return it == consts.end() ? nullptr : &it->second;
            }

            namespace
            {
                // A spec's type as the typer reads it until it binds variables and calls function types:
                // a variable unknown, a function type a function
                Type typerType(const Type& t)
                {
                    if (t.kinds & Type::Variable)
                        return Type::of(Type::Unknown);

                    Type out = t;
                    out.function = nullptr;

                    if (out.element)
                        out.element = std::make_shared<const Type>(typerType(*out.element));

                    return out;
                }
            }

            const NativeSignature* ProgramTypes::signatureOf(const std::string& name)
            {
                auto it = signatures.find(name);

                if (it == signatures.end())
                {
                    std::optional<NativeSignature> signature;
                    const NativeFacts facts(vmPtr);

                    for (const NativeShape& shape : facts.shapes(name))
                    {
                        NativeSignature::Overload overload;
                        overload.result = typerType(shape.result);
                        overload.variadic = shape.variadic;

                        for (const Type& parameter : shape.parameters)
                            overload.parameters.push_back(typerType(parameter));

                        if (not signature)
                            signature.emplace();

                        signature->overloads.push_back(std::move(overload));
                    }

                    it = signatures.emplace(name, std::move(signature)).first;
                }

                return it->second ? &*it->second : nullptr;
            }

            ProgramTypes::~ProgramTypes() = default;

            const FunctionTypes& ProgramTypes::typeOf(const FunctionStatement& f, const std::vector<Type>& given)
            {
                const std::vector<Type> parameters = effective(f, given);
                const auto key = std::make_pair(&f, keyOf(parameters));

                auto it = typed.find(key);

                if (it != typed.end())
                    return *it->second;

                auto types = std::make_unique<FunctionTypes>();
                types->function = &f;
                types->parameters = parameters;

                FunctionTypes& out = *types;
                typed.emplace(key, std::move(types));
                order.push_back(&out);

                inProgress.insert(key);
                FunctionTyper(*this, out).run(f);
                inProgress.erase(key);

                return out;
            }

            std::vector<const FunctionTypes*> ProgramTypes::all() const
            {
                return order;
            }
        }
    }
}
