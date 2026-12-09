#include "stdafx.h"

#include "typer.h"
#include "native_facts.h"

#include "../pass/program_view.h"
#include "../pass/ast_analysis.h"
#include "Interpreter/expression.h"
#include "Interpreter/statement.h"
#include "Interpreter/typespec.h"
#include "Compiler/vm.h"

#include <algorithm>
#include <functional>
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

                // How deep an element chain is followed: the value itself (depth 0) and MaxNesting element
                // levels below it, plus one more, the unknown a deeper element was cut to
                constexpr int MaxSiteDepth = MaxNesting + 1;

                struct Local
                {
                    Type type;
                    bool specified = false;  // `name: type`: whatever it is given, it holds its specifier's type
                    Type declared;           // that type, when specified
                    std::string key;         // its entry in FunctionTypes::locals: the name, "name#2" for a second declaration
                };

                using Scope = std::map<std::string, Local>;

                struct TypeEnv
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

                    bool operator==(const TypeEnv& other) const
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
                TypeEnv join(const TypeEnv& a, const TypeEnv& b)
                {
                    if (not a.live)
                        return b;

                    if (not b.live)
                        return a;

                    TypeEnv out = a;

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

                struct TypeLoop
                {
                    std::vector<TypeEnv> breaks;
                    std::vector<TypeEnv> continues;
                };

                // A parameter of a shape takes the argument: its kinds (none aside) fit, a float takes an int
                bool accepts(const Type& parameter, const Type& argument)
                {
                    if (parameter.kinds & Type::Unknown)
                        return true;

                    const uint16_t given = argument.withoutNone().kinds;

                    if (given == 0)
                        return true;

                    const uint16_t allowed = widenedKinds(parameter);

                    return (given & ~allowed) == 0;
                }

                // The fewest arguments a shape takes: a variadic last parameter takes none or more, and
                // trailing parameters written with `?` may be left out (`sort(xs)`: no comparator)
                size_t fewestArguments(const NativeShape& shape)
                {
                    size_t fewest = shape.parameters.size() - (shape.variadic ? 1 : 0);

                    while (fewest > 0)
                    {
                        const Type& last = shape.parameters[fewest - 1];

                        // `any` holds none too, but a parameter written `any` is still to be given
                        if (not (last.kinds & Type::None) or (last.kinds & Type::Unknown))
                            break;

                        --fewest;
                    }

                    return fewest;
                }

                // A variable seen: bound to the join of every argument part of known kinds (`max(1, 2.5)`
                // is int|float), or only to parts that are nothing yet (a loop's first round), which bind it
                // to nothing yet
                struct Binding
                {
                    std::optional<Type> type;
                    bool nothingYet = false;
                };

                void bind(const Type& parameter, const Type& argument, std::map<std::string, Binding>& bindings)
                {
                    if (parameter.kinds & Type::Variable)
                    {
                        Binding& binding = bindings[parameter.variable];

                        // `T?` given an int?: T is the int
                        const Type value = (parameter.kinds & Type::None) ? argument.withoutNone() : argument;

                        if (value.kinds != 0)
                            binding.type = binding.type ? binding.type->join(value) : value;
                        else
                            binding.nothingYet = true;
                    }

                    if (parameter.element and argument.element and (parameter.kinds & argument.kinds & (Type::List | Type::Table)))
                        bind(*parameter.element, *argument.element, bindings);

                    if (parameter.function and argument.function)
                    {
                        const auto& p = *parameter.function;
                        const auto& a = *argument.function;

                        for (size_t i = 0; i < p.parameters.size() and i < a.parameters.size(); ++i)
                            bind(p.parameters[i], a.parameters[i], bindings);

                        bind(p.result, a.result, bindings);
                    }
                }

                Type substitute(const Type& t, const std::map<std::string, Binding>& bindings)
                {
                    Type out = t;

                    if (t.element)
                        out.element = std::make_shared<const Type>(substitute(*t.element, bindings));

                    if (t.function)
                    {
                        auto shape = std::make_shared<FunctionShape>(*t.function);

                        for (Type& parameter : shape->parameters)
                            parameter = substitute(parameter, bindings);

                        shape->result = substitute(shape->result, bindings);
                        out.function = shape;
                    }

                    if (t.kinds & Type::Variable)
                    {
                        out.kinds &= static_cast<uint16_t>(~Type::Variable);
                        out.variable.clear();

                        const auto it = bindings.find(t.variable);
                        Type bound = Type::unknown();

                        if (it != bindings.end() and it->second.type)
                            bound = *it->second.type;
                        else if (it != bindings.end() and it->second.nothingYet)
                            bound = Type::nothingYet();

                        out = out.join(bound);
                    }

                    return out;
                }

                // A parameter of a shape may take the argument at run time: one of the kinds it may hold
                // fits (none aside, as accepts reads it), or what it holds is not known
                bool mayAccept(const Type& parameter, const Type& argument)
                {
                    if ((parameter.kinds & (Type::Unknown | Type::Variable)) or (argument.kinds & Type::Unknown))
                        return true;

                    const uint16_t given = argument.withoutNone().kinds;

                    if (given == 0)
                        return true;

                    const uint16_t allowed = widenedKinds(parameter);

                    return (given & allowed) != 0;
                }

                // What a native gives, when it returns, given arguments no shape takes as typed (an unknown,
                // a union): the join of the results of the shapes they may fit at run time. A native raises
                // on arguments no shape takes (NativeSignatures.ANativeRaisesOutsideItsShapes), so a call
                // that returned went through one of these. Only a plain result: a list, a table or a function
                // is a site or an alias the call would make, and a result taken from an argument is as
                // unknown as it
                std::optional<Type> resultWhenReturning(const std::vector<NativeShape>& shapes, const std::vector<Type>& given)
                {
                    std::optional<Type> out;

                    for (const NativeShape& shape : shapes)
                    {
                        const size_t count = shape.parameters.size();

                        if (given.size() < fewestArguments(shape) or (not shape.variadic and given.size() > count))
                            continue;

                        bool fits = true;
                        std::map<std::string, Binding> bindings;

                        for (size_t i = 0; i < given.size() and fits; ++i)
                        {
                            const Type& parameter = shape.parameters[std::min(i, count - 1)];

                            fits = mayAccept(parameter, given[i]);
                            bind(parameter, given[i], bindings);

                            if (shape.spec->params[std::min(i, count - 1)].effects & Returned)
                                return std::nullopt;
                        }

                        if (not fits)
                            continue;

                        if (shape.spec->from.kind != ResultFrom::Fresh)
                            return std::nullopt;

                        const Type result = substitute(shape.result, bindings);
                        out = out ? out->join(result) : result;
                    }

                    const uint16_t plain = Type::Int | Type::Float | Type::Bool | Type::String | Type::None;

                    if (not out or out->kinds == 0 or (out->kinds & ~plain))
                        return std::nullopt;

                    return out;
                }

                // The argument a spec's index names (a placement's `into`, a source's `arg`; -1 for none),
                // nullptr when the call gave fewer
                const Type* argumentAt(const std::vector<Type>& given, int8_t i)
                {
                    return i >= 0 and static_cast<size_t>(i) < given.size() ? &given[static_cast<size_t>(i)] : nullptr;
                }

                class FunctionTyper
                {
                public:
                    FunctionTyper(ProgramTypes& program, FunctionTypes& facts) : program(program), facts(facts) {}

                    void run(const FunctionStatement& f)
                    {
                        const TypeSpecPtr returnSpec = f.returnType;

                        // The sites settle over whole walks: a push late in the body reaches a read early
                        for (int round = 0; round < MaxRounds; ++round)
                        {
                            const auto sitesBefore = facts.sites;
                            const Type returnsBefore = returns;

                            env = TypeEnv{};
                            env.scopes.emplace_back();

                            size_t index = 0;

                            for (auto params = f.parameters; not params.empty(); params.pop(), ++index)
                            {
                                const auto& p = params.front();

                                if (not p or p->kind() != AstKind::Var)
                                    continue;

                                const std::string name = std::static_pointer_cast<Var>(p)->name.text;
                                const TypeSpecPtr spec = index < f.parameterTypes.size() ? f.parameterTypes[index] : nullptr;

                                Type type = Type::unknown();

                                if (spec)
                                    type = Type::fromSpec(*spec);
                                else if (index < facts.parameters.size())
                                    type = facts.parameters[index];

                                if (index >= facts.parameters.size())
                                    facts.parameters.push_back(type);
                                else
                                    facts.parameters[index] = type;

                                declare(name, type, spec != nullptr, p.get(), static_cast<int>(f.name.line));
                                record(p.get(), type);
                            }

                            statement(f.body);

                            // Falling off the end gives none
                            if (env.live)
                                returns = returns.join(Type::of(Type::None));

                            if (facts.sites == sitesBefore and returns == returnsBefore)
                                break;

                            // Still changing at the last round: any site may still change (a chain longer
                            // than the rounds reaches the ones not changed yet), so none is known
                            if (round == MaxRounds - 1)
                            {
                                for (uint32_t site = 0; site < facts.sites.size(); ++site)
                                    escaped.insert(site);

                                returns = Type::unknown();
                            }
                        }

                        facts.returns = returnSpec ? Type::fromSpec(*returnSpec) : returns;
                        facts.ownReturnLevels = returnSpec or facts.readsForeign ? 0 : ownLevels(returns);
                        resolveAll();
                    }

                private:
                    ProgramTypes& program;
                    FunctionTypes& facts;

                    TypeEnv env;
                    Type returns;
                    std::vector<TypeLoop> loops;

                    std::map<std::pair<const void*, int>, uint32_t> siteOf;  // A literal's (or a call's, by level) site id, the same each round
                    std::set<uint32_t> escaped;
                    // Sites made from a list this function does not hold as its own (a return type's word, a callee's
                    // parameter, a copy of a specifier's list): foreign whatever is written into them
                    std::set<uint32_t> tainted;

                    std::set<std::string> captured;         // Locals (by key) a lambda or nested fun names: what they hold escapes
                    std::set<std::string> capturedWritten;  // Those it assigns: unknown

                    std::unordered_map<const void*, std::string> keyOfDeclaration;  // A declaration's key in facts.locals
                    std::map<std::string, int> declarationsOf;                     // How many declarations of a name

                    // ---- Facts

                    void record(const Expression* e, const Type& t)
                    {
                        auto& known = facts.expressions[e];
                        known = known.join(t);
                    }

                    void note(const std::string& name, const Type& t)
                    {
                        auto& known = facts.locals[name];
                        known = known.join(t);
                    }

                    // ---- Sites

                    // What an element of a list or table is, its sites' elements and its own
                    Type elementOf(const Type& container)
                    {
                        Type element = container.element ? *container.element : Type::nothingYet();

                        for (uint32_t site : container.sites)
                            element = element.join(escaped.count(site) ? Type::unknown() : facts.sites[site]);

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
                                facts.sites[site] = facts.sites[site].join(value);
                        }

                        // Stored where this function does not follow: what it holds is reached from there
                        if (container.sites.empty() or (container.kinds & Type::Unknown))
                            escape(value);
                    }

                    void typedWrite(const Expression* at, const Type& element, const Type& written)
                    {
                        for (auto& w : facts.typedWrites)
                        {
                            if (w.at == at)
                            {
                                w.written = w.written.join(written);
                                return;
                            }
                        }

                        facts.typedWrites.push_back(TypedWrite{at, element, written});
                    }

                    // The last round's word wins: a call seen first before what it is given was known
                    void callFact(const CallExpression* c, CallFact::Target target, const std::string& name, const std::string& reason = "",
                                  const FunctionTypes* callee = nullptr)
                    {
                        for (auto& f : facts.calls)
                        {
                            if (f.call == c)
                            {
                                f = CallFact{c, target, name, reason, callee};
                                return;
                            }
                        }

                        facts.calls.push_back(CallFact{c, target, name, reason, callee});
                    }

                    void escape(const Type& value)
                    {
                        for (uint32_t site : value.sites)
                        {
                            if (escaped.insert(site).second)
                                escape(facts.sites[site]);
                        }

                        if (value.element)
                            escape(*value.element);
                    }

                    // A type with its sites' elements written in, for the facts kept
                    Type resolved(const Type& t, int depth = 0)
                    {
                        if (depth > MaxSiteDepth)
                            return Type::unknown();

                        Type out = t;

                        if (not t.sites.empty() or t.element)
                        {
                            Type element = elementOf(t);
                            out.element = std::make_shared<Type>(resolved(element, depth + 1));
                            out.sites.clear();
                        }

                        return out;
                    }

                    // The three predicates below read a value's sites; they treat an escaped site and a
                    // tainted site (one something else wrote to) differently:
                    //
                    //   predicate                 escaped site             tainted site
                    //   foreign                   true (not followed)      true
                    //   readsUnfollowedEntries    skipped (reads unknown)  true
                    //   ownLevels                 stops the count          stops the count

                    // A list or table that is, at some level, not only sites of this function that never
                    // escaped: an element type no site holds (a specifier's, a parameter's, a native's
                    // word), so what is written into it elsewhere is not followed
                    bool foreign(const Type& t, int depth = 0) const
                    {
                        if (not (t.kinds & (Type::List | Type::Table)))
                            return false;

                        if (depth > MaxSiteDepth or t.element or t.sites.empty())
                            return true;

                        for (uint32_t site : t.sites)
                        {
                            if (escaped.count(site) or tainted.count(site) or foreign(facts.sites[site], depth + 1))
                                return true;
                        }

                        return false;
                    }

                    // How many levels of a value, outermost first, are lists or tables of this function's
                    // own sites only, none escaped or tainted: what a caller may follow as its own
                    int ownLevels(const Type& t) const
                    {
                        Type level = t;
                        int own = 0;

                        for (; own <= 3 and (level.kinds & (Type::List | Type::Table)); ++own)
                        {
                            if (level.element or level.sites.empty())
                                break;

                            Type next;
                            bool clean = true;

                            for (uint32_t site : level.sites)
                            {
                                clean = clean and not escaped.count(site) and not tainted.count(site);
                                next = next.join(facts.sites[site]);
                            }

                            if (not clean)
                                break;

                            level = next;
                        }

                        return own;
                    }

                    // A list or table whose entries, read, are a word rather than what was followed: at some
                    // level an element type no site holds (an annotation, a parameter's list) or a tainted
                    // site. A site that escaped is not: its entries read as unknown already
                    bool readsUnfollowedEntries(const Type& t, int depth = 0) const
                    {
                        if (not (t.kinds & (Type::List | Type::Table)))
                            return false;

                        if (depth > MaxSiteDepth or t.element or t.sites.empty())
                            return true;

                        for (uint32_t site : t.sites)
                        {
                            if (escaped.count(site))
                                continue;

                            if (tainted.count(site) or readsUnfollowedEntries(facts.sites[site], depth + 1))
                                return true;
                        }

                        return false;
                    }

                    // Entries of a list or table not its own are read: a value read may be anything
                    // something else wrote there (an annotation says only what entered)
                    void readFrom(const Type& container)
                    {
                        if (readsUnfollowedEntries(container))
                            facts.readsForeign = true;
                    }

                    void resolveAll()
                    {
                        for (const auto& [e, t] : facts.expressions)
                        {
                            if (foreign(t))
                                facts.foreign.insert(e);
                        }

                        for (auto& [e, t] : facts.expressions)
                            t = resolved(t);

                        for (auto& [name, t] : facts.locals)
                            t = resolved(t);

                        for (auto& t : facts.parameters)
                            t = resolved(t);

                        facts.returns = resolved(facts.returns);

                        for (uint32_t site = 0; site < facts.sites.size(); ++site)
                            facts.sites[site] = escaped.count(site) ? Type::unknown() : resolved(facts.sites[site]);
                    }

                    // ---- Locals

                    // A body not followed (a lambda, a nested fun) may run at any later point: every local of
                    // this function it names holds what escapes from then on, and one it assigns is unknown
                    void captures(const StatementPtr& body)
                    {
                        if (not body)
                            return;

                        ast::eachExpr(body, [this](const ExprPtr& e) {
                            std::string name;
                            bool written = false;

                            switch (e->kind())
                            {
                                case AstKind::Var:    name = std::static_pointer_cast<Var>(e)->name.text; break;
                                case AstKind::Assign: name = std::static_pointer_cast<Assign>(e)->name.text; written = true; break;

                                case AstKind::PreFixExpression:
                                case AstKind::PostFixExpression:
                                {
                                    const IncrementParts step = incrementParts(e);
                                    name = step.target ? "" : step.name->text;
                                    written = true;
                                    break;
                                }

                                default: return;
                            }

                            Local* local = name.empty() ? nullptr : env.find(name);

                            if (not local)
                                return;

                            captured.insert(local->key);
                            escape(local->type);

                            if (written)
                            {
                                capturedWritten.insert(local->key);
                                local->type = Type::unknown();
                                note(local->key, local->type);
                            }
                        }, true);
                    }

                    // A local declared by `by` (its statement or its parameter), on `line`: keyed apart from
                    // any other declaration of the name, the same key every round
                    void declare(const std::string& name, const Type& t, bool specified, const void* by, int line)
                    {
                        auto known = keyOfDeclaration.find(by);

                        if (known == keyOfDeclaration.end())
                        {
                            const int seen = ++declarationsOf[name];
                            known = keyOfDeclaration.emplace(by, seen == 1 ? name : name + "#" + std::to_string(seen)).first;
                            facts.localLines[known->second] = line;
                        }

                        Local local;
                        local.type = capturedWritten.count(known->second) ? Type::unknown() : t;
                        local.specified = specified;
                        local.declared = specified ? t : Type::nothingYet();
                        local.key = known->second;

                        if (captured.count(local.key))
                            escape(t);

                        env.scopes.back()[name] = local;
                        note(local.key, local.type);
                        facts.localKeys[by] = local.key;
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

                            // Held by a lambda too: what it holds is reached from there
                            if (captured.count(local->key))
                                escape(local->type);

                            if (capturedWritten.count(local->key))
                                local->type = Type::unknown();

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

                        return Type::unknown();
                    }

                    Type arithmetic(TokenType op, const Type& left, const Type& right)
                    {
                        const Type a = left.withoutNone();
                        const Type b = right.withoutNone();

                        // The first round of a loop: what is not known yet adds nothing
                        if (a.kinds == 0 or b.kinds == 0)
                            return Type::nothingYet();

                        if ((a.kinds | b.kinds) & Type::Unknown)
                            return Type::unknown();

                        uint16_t kinds = 0;

                        if ((a.kinds & Type::Int) and (b.kinds & Type::Int))
                            kinds |= Type::Int;

                        if (numeric(a) and numeric(b) and ((a.kinds | b.kinds) & Type::Float))
                            kinds |= Type::Float;

                        if (op == TokenType::PLUS and (a.kinds & Type::String) and (b.kinds & Type::String))
                            kinds |= Type::String;

                        // Anything else (a string and a number, a list...) is what the VM's helper makes of it
                        const uint16_t covered = Type::Int | Type::Float | (op == TokenType::PLUS ? Type::String : 0);

                        const bool outsideCovered = (a.kinds & ~covered) or (b.kinds & ~covered);
                        const bool stringAndNumber = op == TokenType::PLUS and ((a.kinds & Type::String) != (b.kinds & Type::String));

                        if (outsideCovered or stringAndNumber)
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
                                    facts.localKeys[e.get()] = local->key;
                                    return local->type;
                                }

                                facts.globalReads.insert(e.get());
                                return global(std::static_pointer_cast<Var>(e)->name.text);
                            }

                            case AstKind::Assign:
                            {
                                auto a = std::static_pointer_cast<Assign>(e);

                                if (Local* local = env.find(a->name.text))
                                    facts.localKeys[e.get()] = local->key;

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
                                    return Type::nothingYet();

                                return (value.kinds & ~(Type::Int | Type::Float)) ? Type::unknown() : Type::of(numeric(value));
                            }

                            case AstKind::PreFixExpression:
                            case AstKind::PostFixExpression:
                            {
                                const IncrementParts step = incrementParts(e);

                                if (step.target)
                                    return expression(step.target);

                                if (Local* local = env.find(step.name->text))
                                    return local->type;

                                return global(step.name->text);
                            }

                            case AstKind::List:
                                return literal(std::static_pointer_cast<List>(e));

                            case AstKind::IndexGet:
                            {
                                auto g = std::static_pointer_cast<IndexGet>(e);
                                const Type object = expression(g->object);
                                expression(g->index);
                                readFrom(object);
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

                                readFrom(object);

                                // A field of a table: one of its values
                                const bool aTable = (object.kinds & Type::Table) and not (object.kinds & ~(Type::Table | Type::None));

                                if (aTable)
                                    return elementOf(object).join(Type::of(Type::None));

                                return Type::unknown();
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
                                captures(std::static_pointer_cast<AnonymousFunction>(e)->body);
                                return Type::of(Type::Function);

                            default:
                                return Type::unknown();  // this
                        }
                    }

                    // A read `x[i]`: an element, or none past the end
                    Type readOf(const Type& object)
                    {
                        const Type value = object.withoutNone();

                        if (value.kinds == 0)
                            return Type::nothingYet();

                        Type out;

                        if (value.kinds & (Type::List | Type::Table))
                            out = out.join(elementOf(value)).join(Type::of(Type::None));

                        if (value.kinds & Type::String)
                            out = out.join(Type::of(Type::String | Type::None));

                        if (value.kinds & ~(Type::List | Type::Table | Type::String))
                            out = out.join(Type::unknown());

                        return out;
                    }

                    // The site of a literal, or of a call making a list or table (`level`: of one held in
                    // it, for a script function's result), the same each round
                    uint32_t siteFor(const void* by, int level = 0)
                    {
                        auto it = siteOf.find({by, level});

                        if (it == siteOf.end())
                        {
                            it = siteOf.emplace(std::make_pair(by, level), static_cast<uint32_t>(facts.sites.size())).first;
                            facts.sites.emplace_back();
                        }

                        return it->second;
                    }

                    // What a script function returns, as this function holds it: each list or table in it
                    // a site of the call, seeded with what the callee says it holds. What is written into
                    // it later, and where it escapes to, is then followed here; taken as it is, it would
                    // read as a specifier's type, whose writes are not. A level that is not the callee's
                    // own (`own`: its first levels that are, ownReturnLevels) is a word, not a list followed
                    // where it was made (a return type, a parameter, a global): its site stays foreign
                    Type returnedBy(const Type& t, const CallExpression* at, int own, int level = 0)
                    {
                        if (level > 3 or not (t.kinds & (Type::List | Type::Table)) or (t.kinds & Type::Unknown))
                            return t;

                        const uint32_t site = siteFor(at, level);

                        if (level >= own)
                            tainted.insert(site);

                        // The level below first: its site may grow facts.sites
                        if (t.element)
                        {
                            const Type element = returnedBy(*t.element, at, own, level + 1);
                            facts.sites[site] = facts.sites[site].join(element);
                        }

                        Type held = t;
                        held.element = nullptr;
                        held.sites = {site};
                        return held;
                    }

                    Type literal(const std::shared_ptr<List>& list)
                    {
                        const uint32_t site = siteFor(list.get());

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
                            return Type::unknown();

                        for (const auto& [module, data] : program.vm()->nativeModules)
                        {
                            const auto it = data.variables.find(name);

                            if (it != data.variables.end())
                                return typeOfElement(it->second.type);
                        }

                        // A global the host defined may be written by any script: unknown
                        return Type::unknown();
                    }

                    // A list given to a script function: a list of its elements (the callee does not see the site)
                    Type passed(const Type& t)
                    {
                        return t.sites.empty() ? t : resolved(t);
                    }

                    // What a list or table holds; unknown for a value that is not one known
                    Type entriesOf(const Type& t)
                    {
                        readFrom(t);

                        if ((t.kinds & Type::Unknown) or (not t.element and t.sites.empty()))
                            return Type::unknown();

                        return elementOf(t);
                    }

                    // A type with its sites' elements written in at each level, its sites kept: a variable bound
                    // to an element still shares the lists and tables it is (indexBy's table holds the very
                    // entries of its list, so a write through it reaches them)
                    Type opened(const Type& t, int depth = 0)
                    {
                        if (depth > MaxSiteDepth or (t.sites.empty() and not t.element))
                            return t;

                        Type out = t;
                        out.element = std::make_shared<Type>(opened(elementOf(t), depth + 1));
                        return out;
                    }

                    // A native's call by the first of its shapes that takes the arguments (nullopt: none does)
                    std::optional<Type> native(const std::vector<NativeShape>& shapes, const std::vector<Type>& given, const CallExpression* at)
                    {
                        // Its variables bind to what the sites hold now
                        std::vector<Type> seen;

                        for (const auto& g : given)
                            seen.push_back(opened(g));

                        for (const NativeShape& shape : shapes)
                        {
                            if (auto instantiated = ProgramTypes::instantiate(shape, seen))
                                return applied(shape, *instantiated, given, at);
                        }

                        return std::nullopt;
                    }

                    // An argument whose entries (WritesElements) or fields (WritesFields, AddsFields) the
                    // native writes, with no placement saying what into it: what its parameter's elements
                    // may be, its variables bound as the call binds them. pop's `[T]` is the list's own
                    // elements, nothing new; `[any]` is anything
                    void writtenWithNoPlacement(const NativeShape& shape, const std::vector<Type>& given, const CallExpression* at)
                    {
                        const NativeSpec& spec = *shape.spec;
                        const size_t count = shape.parameters.size();

                        std::set<size_t> placed;

                        for (const Param& param : spec.params)
                        {
                            if (param.placement.kind != Placement::Nowhere and param.placement.into >= 0)
                                placed.insert(static_cast<size_t>(param.placement.into));
                        }

                        std::map<std::string, Binding> bindings;

                        // Bound to what the sites hold now, as native() binds them. A named value: given a
                        // temporary, the call would be std::bind's (found through std::map), a better match
                        for (size_t i = 0; i < given.size(); ++i)
                        {
                            const Type seen = opened(given[i]);
                            bind(shape.parameters[std::min(i, count - 1)], seen, bindings);
                        }

                        for (size_t i = 0; i < given.size(); ++i)
                        {
                            const size_t p = std::min(i, count - 1);
                            const Type& parameter = shape.parameters[p];
                            const uint32_t effects = spec.params[p].effects;

                            const uint16_t maybeAny = Type::Unknown | Type::Variable;
                            const bool entries = (effects & WritesElements) and (parameter.kinds & (Type::List | maybeAny));
                            const bool fields = (effects & (WritesFields | AddsFields)) and (parameter.kinds & (Type::Table | maybeAny));

                            if (placed.count(i) or not (entries or fields))
                                continue;

                            writeInto(given[i], parameter.element ? substitute(*parameter.element, bindings) : Type::unknown(), at);
                        }
                    }

                    // A call by its shape: what it does to its arguments, then its result
                    Type applied(const NativeShape& shape, const Type& instantiated, const std::vector<Type>& given, const CallExpression* at)
                    {
                        writeArguments(shape, given, at);
                        return resultOf(shape, instantiated, given, at);
                    }

                    // Each argument put somewhere is written there, and only what the spec says may be kept or
                    // handed to a function escapes
                    void writeArguments(const NativeShape& shape, const std::vector<Type>& given, const CallExpression* at)
                    {
                        const NativeSpec& spec = *shape.spec;

                        // A variadic last parameter takes every argument past it
                        const size_t last = shape.parameters.size() - 1;

                        // A script run, or a function given that is called with what the spec does not say:
                        // anything given may be kept by what runs
                        bool unknown = (spec.flags & RunsScripts) != 0;

                        for (size_t i = 0; i < given.size(); ++i)
                        {
                            const size_t p = std::min(i, last);

                            if ((shape.parameters[p].kinds & Type::Function) and spec.params[p].calls.with.kind == Source::Unsaid)
                                unknown = true;
                        }

                        for (size_t i = 0; i < given.size(); ++i)
                        {
                            const Param& param = spec.params[std::min(i, last)];

                            if (unknown or (param.effects & Keeps))
                                escape(given[i]);

                            if (const Type* into = argumentAt(given, param.placement.into))
                            {
                                if (param.placement.kind == Placement::StoredIn)
                                    writeInto(*into, given[i], at);
                                else if (param.placement.kind == Placement::EntriesStoredIn)
                                    writeInto(*into, entriesOf(given[i]), at);
                            }

                            // The function given is called with an argument's entries: what it does to them
                            // is not followed (its keys are ints and strings, nothing to follow)
                            if (param.calls.with.kind == Source::ElementsOf)
                            {
                                if (const Type* of = argumentAt(given, param.calls.with.arg))
                                    escape(entriesOf(*of));
                            }
                        }

                        writtenWithNoPlacement(shape, given, at);
                    }

                    // What the call gives, its arguments written: an entry or a field of one, an argument
                    // itself, a new list or table of its own, or the shape's result
                    Type resultOf(const NativeShape& shape, const Type& instantiated, const std::vector<Type>& given, const CallExpression* at)
                    {
                        const NativeSpec& spec = *shape.spec;

                        // A variadic last parameter takes every argument past it
                        const size_t last = shape.parameters.size() - 1;

                        if (spec.from.kind == ResultFrom::EntryOf)
                        {
                            if (const Type* of = argumentAt(given, spec.from.arg))
                                return entriesOf(*of).join(Type::of(Type::None));
                        }

                        // One of its entries, or the fallback given (none without one): the very values, so a
                        // write through the result reaches where they are
                        if (spec.from.kind == ResultFrom::FieldOf)
                        {
                            if (const Type* of = argumentAt(given, spec.from.arg))
                            {
                                const Type* fallback = argumentAt(given, spec.from.fallback);
                                return entriesOf(*of).join(fallback ? *fallback : Type::of(Type::None));
                            }

                            for (const auto& g : given)
                                escape(g);

                            return Type::unknown();
                        }

                        // The argument itself, after the writes
                        // A variadic last parameter takes every argument past it
                        for (size_t i = 0; i < given.size(); ++i)
                        {
                            if (spec.params[std::min(i, last)].effects & Returned)
                                return given[i];
                        }

                        // A new list or table of its own is a site of this call, as a literal is: what is
                        // written into it later is seen, not taken as a specifier's type
                        const bool fresh = spec.from.kind == ResultFrom::Fresh or spec.from.kind == ResultFrom::Holding;

                        // Made from a list or table not this function's own (a copy of a specifier's list):
                        // its entries are what something else may have written there, not the type's word
                        bool fromForeign = false;

                        if (not shape.variables.empty() or spec.from.kind == ResultFrom::Holding)
                        {
                            for (const auto& g : given)
                                fromForeign = fromForeign or foreign(g);
                        }

                        if (fresh and (instantiated.kinds & (Type::List | Type::Table)) and not (instantiated.kinds & Type::Unknown))
                        {
                            const uint32_t site = siteFor(at);

                            if (fromForeign)
                                tainted.insert(site);

                            if (instantiated.element)
                                facts.sites[site] = facts.sites[site].join(*instantiated.element);

                            Type t = instantiated;
                            t.element = nullptr;
                            t.sites = {site};
                            return t;
                        }

                        // A value bound from such entries (an escaped list's read as unknown already)
                        if (not shape.variables.empty())
                        {
                            for (const auto& g : given)
                                facts.readsForeign = facts.readsForeign or readsUnfollowedEntries(g);
                        }

                        return instantiated;
                    }

                    Type call(const std::shared_ptr<CallExpression>& c)
                    {
                        std::vector<ExprPtr> args;

                        for (auto queue = c->args; not queue.empty(); queue.pop())
                            args.push_back(queue.front());

                        if (c->caller and c->caller->kind() == AstKind::Get)
                            return methodCall(c.get(), *std::static_pointer_cast<Get>(c->caller), args);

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

                            return unknownCall(c.get(), CallFact::Target::Value, name, "", given);
                        }

                        record(c->caller.get(), Type::of(Type::Function));

                        const auto& view = program.program();

                        if (view.defined.count(name))
                            return scriptCall(c.get(), name, given);

                        // A native's name given something else somewhere: what it calls is not known. A
                        // class says so, since nothing else in the message would tell
                        if (view.poisoned.count(name))
                        {
                            const char* reason = view.classes.count(name) ? "is a class: a native fun can't make class instances yet"
                                                                          : "is not a function it can compile";
                            return unknownCall(c.get(), CallFact::Target::Unknown, name, reason, given);
                        }

                        return nativeCall(c.get(), name, given);
                    }

                    // A call whose result is not known: what it is given may be kept by what it runs
                    Type unknownCall(const CallExpression* c, CallFact::Target target, const std::string& name, const std::string& reason,
                                     const std::vector<Type>& given)
                    {
                        callFact(c, target, name, reason);

                        for (const auto& g : given)
                            escape(g);

                        return Type::unknown();
                    }

                    // The method form `xs.push(v)`: a list's, else a call of what the field holds
                    Type methodCall(const CallExpression* c, const Get& get, const std::vector<ExprPtr>& args)
                    {
                        const Type object = expression(get.object);

                        std::vector<Type> rest;

                        for (const auto& a : args)
                            rest.push_back(expression(a));

                        record(c->caller.get(), Type::of(Type::Function));

                        const bool aList = object.isListOrNone();

                        // A list's method runs its `__` native, the list first
                        if (aList and program.natives().isListMethod(get.name.text))
                        {
                            std::vector<Type> all{object};
                            all.insert(all.end(), rest.begin(), rest.end());

                            if (auto given = native(program.natives().shapes(listNativeName(get.name.text)), all, c))
                            {
                                callFact(c, CallFact::Target::ListNative, get.name.text);
                                return *given;
                            }
                        }

                        return unknownCall(c, CallFact::Target::Value, get.name.text, "", rest);
                    }

                    // A script function: compiled along when defined once and never written
                    Type scriptCall(const CallExpression* c, const std::string& name, const std::vector<Type>& given)
                    {
                        const auto& view = program.program();
                        const auto fn = view.functions.find(name);

                        if (view.defined.at(name) != 1 or view.poisoned.count(name) or fn == view.functions.end())
                            return unknownCall(c, CallFact::Target::Unknown, name, "is not a function it can compile", given);

                        std::vector<Type> parameters;

                        for (const auto& g : given)
                        {
                            // What it is given is not known yet (a loop's first round): wait for it
                            if (g.kinds == 0)
                            {
                                callFact(c, CallFact::Target::Script, name);
                                return Type::nothingYet();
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
                            callFact(c, CallFact::Target::Script, name, "", running);

                            if (callee.returnType)
                                return returnedBy(Type::fromSpec(*callee.returnType), c, 0);

                            running->recursive = true;
                            return Type::unknown();
                        }

                        const FunctionTypes& typed = program.typeOf(callee, parameters);
                        callFact(c, CallFact::Target::Script, name, "", &typed);

                        // It read entries of a list not its own: a value it gives back, a scalar as much
                        // as a list, may be anything, and so may what this function makes of it (a return
                        // type converts what it gives, so its word holds). The types stay the callee's word
                        // for the typed-natives compiler; this function is marked as reading one itself
                        if (typed.readsForeign and not callee.returnType)
                            facts.readsForeign = true;

                        return returnedBy(typed.returns, c, typed.ownReturnLevels);
                    }

                    // A native, by the first of its shapes that takes these arguments
                    Type nativeCall(const CallExpression* c, const std::string& name, const std::vector<Type>& given)
                    {
                        const std::vector<NativeShape>& shapes = program.natives().shapes(name);

                        if (shapes.empty())
                            return unknownCall(c, CallFact::Target::Unknown, name, "has no signature", given);

                        if (auto result = native(shapes, given, c))
                        {
                            // push(xs, v), __push(xs, v) and a list's other methods on a list: a list's call
                            const bool onAList = not given.empty() and given.front().isListOrNone();
                            const bool aListMethod = onAList and program.natives().isListMethod(methodName(name));

                            callFact(c, aListMethod ? CallFact::Target::ListNative : CallFact::Target::Native, name);
                            return *result;
                        }

                        for (const auto& g : given)
                            escape(g);

                        std::string types;

                        for (const auto& g : given)
                            types += (types.empty() ? "" : ", ") + g.text();

                        callFact(c, CallFact::Target::Native, name, "does not take (" + types + ")");

                        // Still a call to compile through the VM, but what it gives when it returns is known
                        if (auto returning = resultWhenReturning(shapes, given))
                            return *returning;

                        return Type::unknown();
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

                                for (auto statements = std::static_pointer_cast<BlockStatement>(s)->statements;
                                     not statements.empty(); statements.pop())
                                    statement(statements.front());

                                if (not env.scopes.empty())
                                    env.scopes.pop_back();

                                return;
                            }

                            case AstKind::IfStatement:
                            {
                                auto i = std::static_pointer_cast<IfStatement>(s);
                                expression(i->condition);

                                TypeEnv before = env;

                                narrow(i->condition, true);
                                statement(i->thenBranch);
                                TypeEnv afterThen = env;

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
                                captures(s);  // a nested fun, a class, an import: not followed here
                                return;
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

                        // One a lambda assigns may change at any call
                        if (not local or capturedWritten.count(local->key))
                            return;

                        // Not none where `!=` holds or `==` does not
                        const bool notNone = (b->op.type == TokenType::NOTEQUAL) == holds;

                        local->type = notNone ? local->type.withoutNone() : Type::of(Type::None);
                    }

                    void loop(const ExprPtr& condition, const StatementPtr& body, const ExprPtr& increment, const ForInStatement* forIn)
                    {
                        TypeEnv header = env;
                        TypeEnv previous = header;
                        std::vector<TypeEnv> breaks;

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
                                {
                                    readFrom(iterable);
                                    element = element.join(elementOf(iterable));
                                }

                                if (iterable.kinds & Type::Table)
                                    element = element.join(Type::of(Type::Int | Type::String));

                                if (iterable.kinds & Type::String)
                                    element = element.join(Type::of(Type::String));

                                if (iterable.kinds & ~(Type::List | Type::Table | Type::String))
                                    element = Type::unknown();

                                env.scopes.emplace_back();
                                declare(forIn->varName.text, element, false, forIn, static_cast<int>(forIn->varName.line));
                            }

                            statement(body);

                            if (forIn and env.live and not env.scopes.empty())
                                env.scopes.pop_back();

                            TypeLoop done = std::move(loops.back());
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

                            TypeEnv next = join(header, env);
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

                    void widen(TypeEnv& header, const TypeEnv& previous)
                    {
                        for (size_t i = 0; i < header.scopes.size() and i < previous.scopes.size(); ++i)
                        {
                            for (auto& [name, local] : header.scopes[i])
                            {
                                auto it = previous.scopes[i].find(name);

                                if (it != previous.scopes[i].end() and it->second.type != local.type)
                                {
                                    local.type = Type::unknown();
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

                        out.push_back(spec ? Type::fromSpec(*spec) : index < given.size() ? given[index] : Type::unknown());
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

            ProgramTypes::ProgramTypes(VM* vm, const ProgramView& program, const std::queue<std::shared_ptr<Statement>>* statements)
                : vmPtr(vm), view(std::make_unique<ProgramView>(program)), facts(std::make_unique<NativeFacts>(vm))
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
                        else if (e->kind() == AstKind::PreFixExpression or e->kind() == AstKind::PostFixExpression)
                            written.insert(incrementParts(e).name->text);
                    }, true);
                }

                // A top-level `const NAME = <literal>` nothing else writes
                for (auto scan = *statements; not scan.empty(); scan.pop())
                {
                    const auto& s = scan.front();

                    if (not s or s->kind() != AstKind::VariableStatement)
                        continue;

                    auto v = std::static_pointer_cast<VariableStatement>(s);

                    // Written `const`, or a `var` ProgramConstsPass proved one (at O3 only, where the
                    // proof is sound)
                    const bool aLiteral = v->isConst and v->expr and v->expr->kind() == AstKind::Atom;

                    if (aLiteral and declarations[v->name.text] == 1 and not written.count(v->name.text))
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

            ProgramTypes::~ProgramTypes() = default;

            std::optional<Type> ProgramTypes::instantiate(const NativeShape& shape, const std::vector<Type>& given)
            {
                const size_t count = shape.parameters.size();

                if (given.size() < fewestArguments(shape) or (not shape.variadic and given.size() > count))
                    return std::nullopt;

                std::map<std::string, Binding> bindings;

                for (size_t i = 0; i < given.size(); ++i)
                {
                    const Type& parameter = shape.parameters[std::min(i, count - 1)];

                    // A variable stands for whatever the call binds it to
                    if (not (parameter.kinds & Type::Variable) and not accepts(parameter, given[i]))
                        return std::nullopt;

                    bind(parameter, given[i], bindings);
                }

                return substitute(shape.result, bindings);
            }

            // Only for an overload's spec with no variables: a variable reads as `any` here, two parameters
            // binding it alike are not checked, and a function parameter's shape is not compared (a function
            // fits one by its kinds alone)
            bool ProgramTypes::argumentFits(const Type& parameter, const Type& argument)
            {
                // Any value fits `any`
                if (parameter.kinds & (Type::Unknown | Type::Variable))
                    return true;

                if (argument.kinds == 0 or (argument.kinds & Type::Unknown) or (argument.kinds & ~parameter.kinds))
                    return false;

                // What a list or table holds, proved too: nothing yet is not
                if (argument.kinds & (Type::List | Type::Table))
                    return argument.element and parameter.element and argumentFits(*parameter.element, *argument.element);

                return true;
            }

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

            std::shared_ptr<Expression> listOperand(const CallExpression& call)
            {
                if (call.caller and call.caller->kind() == AstKind::Get)
                    return std::static_pointer_cast<Get>(call.caller)->object;

                return call.args.empty() ? nullptr : call.args.front();
            }

            std::vector<const FunctionTypes*> reachedFrom(const FunctionTypes& entry)
            {
                std::vector<const FunctionTypes*> out;

                std::function<void(const FunctionTypes*)> reach = [&](const FunctionTypes* from) {
                    if (not from or std::find(out.begin(), out.end(), from) != out.end())
                        return;

                    out.push_back(from);

                    for (const auto& call : from->calls)
                        if (call.target == CallFact::Target::Script)
                            reach(call.callee);
                };

                reach(&entry);
                return out;
            }

            uint16_t widenedKinds(const Type& parameter)
            {
                return parameter.kinds | ((parameter.kinds & Type::Float) ? Type::Int : 0);
            }
        }
    }
}
