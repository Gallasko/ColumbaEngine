#include "stdafx.h"

#include "ssa.h"

#include "../pass/ast_analysis.h"

#include "Interpreter/statement.h"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            std::vector<ValueId> BodyIR::leaves(ValueId v) const
            {
                std::vector<bool> seen(nodes.size(), false);
                std::vector<ValueId> todo{v};
                std::vector<ValueId> out;

                while (not todo.empty())
                {
                    const ValueId at = todo.back();
                    todo.pop_back();

                    if (at >= nodes.size() or seen[at])
                        continue;

                    seen[at] = true;

                    if (nodes[at].op == Op::Phi)
                        todo.insert(todo.end(), nodes[at].in.begin(), nodes[at].in.end());
                    else
                        out.push_back(at);
                }

                std::sort(out.begin(), out.end());
                return out;
            }

            std::string BodyIR::dump(const std::function<std::string(const void* origin)>& note) const
            {
                std::ostringstream out;

                auto keyText = [this](KeyId k) -> std::string
                {
                    auto it = keyNames.find(k);

                    if (it != keyNames.end())
                        return it->second;

                    return k == Locations::AnyKey ? "*" : "#" + std::to_string(k);
                };

                auto operands = [&out](const Node& n)
                {
                    for (auto v : n.in)
                        out << " %" << v;
                };

                for (size_t i = 0; i < nodes.size(); ++i)
                {
                    const Node& n = nodes[i];
                    out << '%' << i << " = ";

                    switch (n.op)
                    {
                        case Op::Const: out << "const " << n.name; break;
                        case Op::Param: out << "param " << n.param; break;
                        case Op::Global: out << "global " << n.name; break;
                        case Op::Literal: out << "literal " << n.name; break;
                        case Op::Field: out << "field %" << (n.in.empty() ? 0 : n.in[0]) << ' ' << keyText(n.key); break;
                        case Op::Phi: out << "phi"; operands(n); break;
                        case Op::Call: out << "call " << (n.name.empty() ? "?" : n.name); operands(n); break;
                        case Op::Native: out << "native " << n.name; operands(n); break;
                        case Op::Pure: out << "pure"; operands(n); break;
                        case Op::Unknown: out << "unknown"; break;
                    }

                    if (note and n.origin)
                    {
                        const std::string noted = note(n.origin);

                        if (not noted.empty())
                            out << "   : " << noted;
                    }

                    out << '\n';
                }

                for (const auto& s : stores)
                    out << "store %" << s.base << ' ' << keyText(s.key) << " %" << s.value << '\n';

                for (const auto& [name, v] : defines)
                    out << "define " << name << " %" << v << '\n';

                for (const auto& [name, v] : rebinds)
                    out << "rebind " << name << " %" << v << '\n';

                for (auto v : returns)
                    out << "return %" << v << '\n';

                for (const auto& c : closures)
                {
                    out << "closure " << c.name << " arity " << c.arity;

                    for (const auto& capture : c.captures)
                        out << ' ' << capture.name << "=%" << capture.outer;

                    out << '\n';
                }

                if (unknown)
                    out << "unknown\n";

                return out.str();
            }

            std::optional<std::string> stringConstKey(const Node& n)
            {
                if (n.op != Op::Const or n.name.size() < 2 or n.name.front() != '"' or n.name.back() != '"')
                    return std::nullopt;

                return n.name.substr(1, n.name.size() - 2);
            }

            namespace
            {
                // The name an expression assigns, "" for one that assigns none
                std::string assignedName(const ExprPtr& e)
                {
                    switch (e->kind())
                    {
                        case AstKind::Assign: return std::static_pointer_cast<Assign>(e)->name.text;
                        case AstKind::PreFixExpression: return std::static_pointer_cast<PreFixExpression>(e)->name.text;
                        case AstKind::PostFixExpression: return std::static_pointer_cast<PostFixExpression>(e)->name.text;
                        default: return "";
                    }
                }

                // The names an expression or a statement assigns, in the statements a top-level var keeps
                // with it too, and in the closures and nested funs inside it: a closure made in a loop may
                // assign a local of it on a later turn
                template <typename Tree>
                void assignedIn(const Tree& tree, std::set<std::string>& out)
                {
                    eachExpr(tree, [&out](const ExprPtr& e) {
                        std::string name = assignedName(e);

                        if (not name.empty())
                            out.insert(std::move(name));
                    }, true, KeptFills::Walk);
                }

                // The names a closure's body reads (`read`) and assigns (`assigned`), in the closures and nested
                // funs inside it too: one of an outer local is a capture
                void namesIn(const StatementPtr& body, std::set<std::string>& read, std::set<std::string>& assigned)
                {
                    eachExpr(body, [&](const ExprPtr& e) {
                        if (e->kind() == AstKind::Var)
                        {
                            read.insert(std::static_pointer_cast<Var>(e)->name.text);
                            return;
                        }

                        std::string name = assignedName(e);

                        if (not name.empty())
                            assigned.insert(std::move(name));
                    }, true, KeptFills::Walk);
                }

                // What the locals hold at a point of the body
                struct Env
                {
                    std::vector<std::map<std::string, ValueId>> scopes;  // innermost last

                    // The tables of the body tracked field by field: what each field holds
                    std::map<ValueId, std::map<KeyId, ValueId>> fields;

                    bool live = true;  // false after a return, a break or a continue
                };

                // An open loop: where its breaks and continues leave from
                struct Loop
                {
                    size_t depth;
                    std::vector<Env> breaks;
                    std::vector<Env> continues;
                };

                // A phi at a loop's header: the local it stands for, in the scope that binds it
                struct HeaderPhi
                {
                    size_t scope;
                    std::string name;
                    ValueId phi;
                };

                // A counted loop whose body is being built: a read of `list` at `counter` in it is one of its entries
                struct OpenRange
                {
                    ValueId list;     // t
                    ValueId counter;  // i: its phi at the loop's header
                    uint32_t loopId;  // Node::loopId
                };

                bool isIntAtom(const ExprPtr& e, int value)
                {
                    if (not e or e->kind() != AstKind::Atom)
                        return false;

                    const auto& v = std::static_pointer_cast<Atom>(e)->value;
                    return v.type == UnionType::INT and v.get<int>() == value;
                }

                // `i++`, `++i` or `i += 1`
                bool countsUp(const ExprPtr& e, const std::string& i)
                {
                    if (not e)
                        return false;

                    switch (e->kind())
                    {
                        case AstKind::PostFixExpression:
                        {
                            auto p = std::static_pointer_cast<PostFixExpression>(e);
                            return p->op.type == TokenType::INCREMENT and p->name.text == i;
                        }

                        case AstKind::PreFixExpression:
                        {
                            auto p = std::static_pointer_cast<PreFixExpression>(e);
                            return p->op.type == TokenType::INCREMENT and p->name.text == i;
                        }

                        case AstKind::Assign:
                        {
                            auto a = std::static_pointer_cast<Assign>(e);

                            if (a->name.text != i or not a->expr or a->expr->kind() != AstKind::BinaryExpression)
                                return false;

                            auto b = std::static_pointer_cast<BinaryExpression>(a->expr);
                            return b->op.type == TokenType::PLUS and b->leftExpr and b->leftExpr->kind() == AstKind::Var and
                                   std::static_pointer_cast<Var>(b->leftExpr)->name.text == i and isIntAtom(b->rightExpr, 1);
                        }

                        default:
                            return false;
                    }
                }

                // Whether a body takes `this` as its first parameter (a method) or only its own
                enum class Receiver { None, This };

                class Builder
                {
                public:
                    Builder(Locations& locs, const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                            const ClassModel* classes, const TypedNames* typedGlobals) :
                        locs(locs), isNotDefined(isNotDefined), natives(natives), classes(classes), typedGlobals(typedGlobals)
                    {
                        ir.keyNames[Locations::AnyKey] = "*";
                    }

                    // `className`: of a method, the class `this` is an instance of
                    BodyIR function(const FunctionStatement& f, Receiver receiver = Receiver::None, const std::string& className = "")
                    {
                        return body(f.parameters, f.parameterTypes, f.returnType, f.body, receiver, className, {});
                    }

                    // A closure's: its captures parameters after its own, bound in a scope around theirs
                    BodyIR closure(const std::queue<ExprPtr>& parameters, const std::vector<TypeSpecPtr>& types, const TypeSpecPtr& returns,
                                   const StatementPtr& statements, const std::vector<std::string>& captured)
                    {
                        env.scopes.emplace_back();
                        return body(parameters, types, returns, statements, Receiver::None, "", captured);
                    }

                    BodyIR topLevel(const StatementPtr& s)
                    {
                        stmt(s);
                        joinCaptures();
                        return std::move(ir);
                    }

                private:
                    // A function's, a method's or a closure's: its parameters (`this` first for a method), then a
                    // closure's captures
                    BodyIR body(const std::queue<ExprPtr>& parameters, const std::vector<TypeSpecPtr>& types, const TypeSpecPtr& returns,
                                const StatementPtr& statements, Receiver receiver, const std::string& className,
                                const std::vector<std::string>& captured)
                    {
                        env.scopes.emplace_back();

                        uint32_t i = 0;

                        if (receiver == Receiver::This)
                        {
                            Node n;
                            n.op = Op::Param;
                            n.param = i++;

                            self = add(std::move(n));
                            inMethod = true;
                            ir.paramTypes.push_back(nullptr);
                            ir.thisClass = className;
                        }

                        size_t index = 0;

                        for (const auto& p : listOf(parameters))
                        {
                            Node n;
                            n.op = Op::Param;
                            n.param = i++;
                            n.origin = p.get();

                            const ValueId v = add(std::move(n));

                            if (p)
                                ir.valueOf[p.get()] = v;

                            if (p and p->kind() == AstKind::Var)
                                bind(env.scopes.back(), std::static_pointer_cast<Var>(p)->name.text, v);

                            const TypeSpecPtr type = index < types.size() ? types[index] : nullptr;

                            ir.paramTypes.push_back(type);
                            convertedBy(v, type);

                            if (type and p and p->kind() == AstKind::Var)
                                typedLocals[std::static_pointer_cast<Var>(p)->name.text] = type;

                            ++index;
                        }

                        // A closure's captures, in the scope around its parameters: a parameter of the
                        // name hides the outer local
                        std::vector<std::pair<std::string, ValueId>> captures;

                        for (const auto& name : captured)
                        {
                            Node n;
                            n.op = Op::Param;
                            n.param = i++;

                            captures.emplace_back(name, add(std::move(n)));
                            bind(env.scopes.front(), name, captures.back().second);
                            ir.paramTypes.push_back(nullptr);
                        }

                        returnType = returns;

                        stmt(statements);

                        ir.endsWithoutReturn = env.live;
                        joinCaptures();

                        // What the closure gives an outer local: the body that made it reads the local as unknown
                        // after a call of it, and it may be any of these
                        for (const auto& [name, param] : captures)
                        {
                            for (auto v : given[name])
                            {
                                if (v != param)
                                    ir.handed.push_back(v);
                            }
                        }

                        return std::move(ir);
                    }

                private:
                    Locations& locs;
                    const std::function<bool(const std::string&)>& isNotDefined;
                    const NativeFacts& natives;
                    const ClassModel* classes;
                    const TypedNames* typedGlobals;
                    bool inMethod = false;

                    // The locals of this body declared with a type, by name, never forgotten: a local of
                    // the same name elsewhere in the body counts as typed too, which only adds writes
                    TypedNames typedLocals;

                    // The body's return type: a list or table returned is converted where it stands
                    TypeSpecPtr returnType;
                    ValueId self = 0;

                    BodyIR ir;
                    Env env;
                    std::vector<Loop> loops;

                    // The counted loops whose body is being built, innermost last
                    std::vector<OpenRange> ranges;

                    // By node: the loops open where it was made, and the stores and the code not followed before it
                    struct MadeAt
                    {
                        size_t loops;
                        size_t stores;
                        size_t unknowns;
                    };

                    std::vector<MadeAt> madeAt;
                    size_t unknownMarks = 0;  // markUnknown calls: a dprint or a class makes no node

                    // The tables no longer tracked field by field
                    std::set<ValueId> escaped;

                    // False once something not tracked is in the body: no table is tracked after it
                    bool tracking = true;

                    // Every value each local is given in the body, by name (locals of one name are one): what a
                    // closure capturing it may find there when it is called
                    std::map<std::string, std::vector<ValueId>> given;

                    // The locals a closure of the body captures, by name: a table they are given may be written
                    // by a call of it, it is not tracked
                    std::set<std::string> captured;

                    // The locals a closure of the body assigns, by name: once it is made, a call of it may change
                    // them at any time, they are read as unknown
                    std::set<std::string> closureAssigned;

                    // A local bound in a scope, given `v`
                    void bind(std::map<std::string, ValueId>& scope, const std::string& name, ValueId v)
                    {
                        scope[name] = v;
                        noteGiven(name, v);
                    }

                    void noteGiven(const std::string& name, ValueId v)
                    {
                        given[name].push_back(v);

                        if (captured.count(name))
                            escape(v);
                    }

                    // A closure made at `origin`, its value a site of its own. `named`: a nested fun, its name bound to it
                    // before its captures are found, so a fun that calls itself captures itself
                    ValueId makeClosure(const void* origin, const std::queue<ExprPtr>& parameters, const StatementPtr& statements,
                                        const AnonymousFunction* anonymous, const FunctionStatement* named)
                    {
                        const ValueId made = newSite(origin, SiteKind::Closure);

                        if (named)
                            bind(env.scopes.back(), named->name.text, made);

                        std::set<std::string> own;

                        for (const auto& p : listOf(parameters))
                        {
                            if (p and p->kind() == AstKind::Var)
                                own.insert(std::static_pointer_cast<Var>(p)->name.text);
                        }

                        std::set<std::string> read, assigned;
                        namesIn(statements, read, assigned);
                        read.insert(assigned.begin(), assigned.end());

                        MadeClosure c;
                        c.site = ir.nodes[made].site;
                        c.name = locs.text(c.site);
                        c.anonymous = anonymous;
                        c.named = named;
                        c.arity = static_cast<uint32_t>(parameters.size());

                        for (const auto& name : read)
                        {
                            ValueId* outer = own.count(name) ? nullptr : local(name);

                            if (not outer)
                                continue;

                            captured.insert(name);

                            for (auto v : given[name])
                                escape(v);

                            if (assigned.count(name))
                            {
                                closureAssigned.insert(name);
                                *outer = make(Op::Unknown, {}, origin);
                            }

                            c.captures.push_back(Capture{name, NoValue});
                        }

                        ir.closures.push_back(std::move(c));
                        return made;
                    }

                    // What each capture is given, once the body is built: every value its local is given, and the
                    // unknown when a closure assigns it
                    void joinCaptures()
                    {
                        for (auto& c : ir.closures)
                        {
                            for (auto& capture : c.captures)
                            {
                                std::vector<ValueId> values = given[capture.name];

                                if (closureAssigned.count(capture.name))
                                    values.push_back(make(Op::Unknown, {}, nullptr));

                                capture.outer = phi(values, nullptr);

                                // Read as unknown once a closure assigns it, it may still be any of them
                                if (closureAssigned.count(capture.name))
                                    ir.handed.push_back(capture.outer);
                            }
                        }
                    }

                    ValueId add(Node n)
                    {
                        ir.nodes.push_back(std::move(n));
                        madeAt.push_back(MadeAt{loops.size(), ir.stores.size(), unknownMarks});
                        return static_cast<ValueId>(ir.nodes.size() - 1);
                    }

                    ValueId make(Op op, std::vector<ValueId> in, const void* origin, const std::string& name = "")
                    {
                        Node n;
                        n.op = op;
                        n.in = std::move(in);
                        n.origin = origin;
                        n.name = name;
                        return add(std::move(n));
                    }

                    ValueId constant(const std::string& text, const void* origin) { return make(Op::Const, {}, origin, text); }

                    // A new list or table made at `origin` (a literal, a class called): its own allocation site
                    ValueId newSite(const void* origin, SiteKind kind, const std::string& className = "")
                    {
                        Node n;
                        n.op = Op::Literal;
                        n.site = locs.site(origin, kind, className);
                        n.name = locs.text(n.site);
                        n.origin = origin;
                        return add(std::move(n));
                    }

                    // The value of each argument, in order
                    std::vector<ValueId> argumentsOf(const std::vector<ExprPtr>& args)
                    {
                        std::vector<ValueId> in;

                        for (const auto& a : args)
                            in.push_back(expr(a));

                        return in;
                    }

                    KeyId nameKey(const std::string& name)
                    {
                        const KeyId k = locs.key(name);
                        ir.keyNames[k] = name;
                        return k;
                    }

                    bool isNameKey(KeyId k) const { return k != Locations::AnyKey and not locs.isParamKey(k); }

                    // The key a value names: a string constant, a parameter, else any
                    KeyId keyOf(ValueId v)
                    {
                        const Node& n = ir.nodes[v];

                        if (const auto text = stringConstKey(n))
                            return nameKey(*text);

                        if (n.op == Op::Param)
                        {
                            const KeyId k = locs.paramKey(n.param);
                            ir.keyNames[k] = "[#" + std::to_string(n.param) + "]";
                            return k;
                        }

                        return Locations::AnyKey;
                    }

                    // A table used otherwise than read or written with a constant key: it escapes, no longer tracked
                    void escape(ValueId v)
                    {
                        if (ir.nodes[v].op == Op::Literal)
                        {
                            escaped.insert(v);
                            env.fields.erase(v);
                        }
                    }

                    void untrackAll()
                    {
                        for (const auto& t : env.fields)
                            escaped.insert(t.first);

                        env.fields.clear();
                    }

                    // Code not followed is here. `handed`: what it is given, NoValue when what it may reach is not known
                    void markUnknown(ValueId handed = NoValue)
                    {
                        ir.unknown = true;
                        ++unknownMarks;
                        tracking = false;
                        untrackAll();

                        if (handed == NoValue)
                            ir.unknownAnything = true;
                        else
                            ir.handed.push_back(handed);
                    }

                    bool isTracked(ValueId t) const { return tracking and not escaped.count(t) and env.fields.count(t); }

                    ValueId phi(const std::vector<ValueId>& values, const void* origin)
                    {
                        std::vector<ValueId> in;

                        for (auto v : values)
                        {
                            if (std::find(in.begin(), in.end(), v) == in.end())
                                in.push_back(v);
                        }

                        if (in.empty())
                            return constant("none", origin);

                        if (in.size() == 1)
                            return in[0];

                        for (auto v : in)
                            escape(v);

                        return make(Op::Phi, std::move(in), origin);
                    }

                    ValueId* local(const std::string& name)
                    {
                        for (auto it = env.scopes.rbegin(); it != env.scopes.rend(); ++it)
                        {
                            auto found = it->find(name);

                            if (found != it->end())
                                return &found->second;
                        }

                        return nullptr;
                    }

                    // A local or a global read. A local a closure assigns may hold anything
                    ValueId read(const std::string& name, const void* origin)
                    {
                        if (auto v = local(name))
                            return closureAssigned.count(name) ? make(Op::Unknown, {}, origin) : *v;

                        return make(Op::Global, {}, origin, name);
                    }

                    void assign(const std::string& name, ValueId v)
                    {
                        if (auto at = local(name))
                        {
                            *at = v;
                            noteGiven(name, v);
                            return;
                        }

                        escape(v);
                        ir.rebinds.emplace_back(name, v);
                    }

                    ValueId readField(ValueId base, KeyId key, const void* origin)
                    {
                        if (isNameKey(key))
                        {
                            if (isTracked(base))
                            {
                                const auto& f = env.fields[base];
                                auto it = f.find(key);

                                if (it != f.end())
                                    return it->second;
                            }
                        }
                        else
                            escape(base);

                        Node n;
                        n.op = Op::Field;
                        n.in = {base};
                        n.key = key;
                        n.origin = origin;
                        return add(std::move(n));
                    }

                    // A `[T]` or `{T}` specifier converts the list or table where it stands: a write of
                    // any entry, of what the entries become (made of them)
                    void convertedBy(ValueId v, const TypeSpecPtr& type)
                    {
                        if (not type or (type->kind != TypeSpec::Kind::List and type->kind != TypeSpec::Kind::Table))
                            return;

                        writeField(v, Locations::AnyKey, make(Op::Pure, {v}, nullptr));
                    }

                    void writeField(ValueId base, KeyId key, ValueId value)
                    {
                        escape(value);

                        if (not isNameKey(key))
                            escape(base);

                        ir.stores.push_back(Store{base, key, value});

                        if (isNameKey(key) and isTracked(base))
                            env.fields[base][key] = value;
                    }

                    // The envs that reach one point, joined: a phi for each local they disagree on
                    Env join(const std::vector<Env>& envs, size_t depth)
                    {
                        std::vector<const Env*> live;

                        for (const auto& e : envs)
                        {
                            if (e.live)
                                live.push_back(&e);
                        }

                        if (live.empty())
                        {
                            Env out = envs.empty() ? env : envs[0];
                            out.scopes.resize(std::min(depth, out.scopes.size()));
                            out.live = false;
                            return out;
                        }

                        Env out = *live[0];
                        out.scopes.resize(std::min(depth, out.scopes.size()));

                        joinLocals(live, out.scopes);
                        out.fields = joinTrackedTables(live);
                        return out;
                    }

                    // Every name bound in any live env, in `scopes` (the first env's, cut to the depth): a phi
                    // where they disagree, an env that lacks it gives an unknown value
                    void joinLocals(const std::vector<const Env*>& live, std::vector<std::map<std::string, ValueId>>& scopes)
                    {
                        for (size_t s = 0; s < scopes.size(); ++s)
                        {
                            std::set<std::string> names;

                            for (const auto* e : live)
                            {
                                if (s < e->scopes.size())
                                {
                                    for (const auto& bound : e->scopes[s])
                                        names.insert(bound.first);
                                }
                            }

                            for (const auto& name : names)
                            {
                                std::vector<ValueId> values;

                                for (const auto* e : live)
                                {
                                    const ValueId* bound = nullptr;

                                    if (s < e->scopes.size())
                                    {
                                        auto it = e->scopes[s].find(name);

                                        if (it != e->scopes[s].end())
                                            bound = &it->second;
                                    }

                                    values.push_back(bound ? *bound : make(Op::Unknown, {}, nullptr));
                                }

                                scopes[s][name] = phi(values, nullptr);
                            }
                        }
                    }

                    // A table is still tracked when every live env tracks it; a field kept when every env knows it
                    std::map<ValueId, std::map<KeyId, ValueId>> joinTrackedTables(const std::vector<const Env*>& live)
                    {
                        std::map<ValueId, std::map<KeyId, ValueId>> fields;

                        for (const auto* e : live)
                        {
                            for (const auto& [t, f] : e->fields)
                            {
                                bool everywhere = not escaped.count(t);

                                for (const auto* other : live)
                                    everywhere = everywhere and other->fields.count(t);

                                if (not everywhere)
                                {
                                    escaped.insert(t);
                                    continue;
                                }

                                if (e != live[0])
                                    continue;

                                auto& joined = fields[t];

                                for (const auto& [k, v] : f)
                                {
                                    std::vector<ValueId> values;

                                    for (const auto* other : live)
                                    {
                                        const auto& of = other->fields.at(t);
                                        auto it = of.find(k);

                                        if (it != of.end())
                                            values.push_back(it->second);
                                    }

                                    if (values.size() == live.size())
                                        joined[k] = phi(values, nullptr);
                                }
                            }
                        }

                        // A phi above may have ended a table
                        for (auto it = fields.begin(); it != fields.end();)
                            it = escaped.count(it->first) ? fields.erase(it) : std::next(it);

                        return fields;
                    }

                    // A loop: phis at its header for the locals it assigns, fed by the end of the body and
                    // each continue; after it, its exit and each break joined. `counted`: the for statement it
                    // is, whose reads `t[i]` may be marked (countedLoop)
                    void loop(const ExprPtr& condition, const StatementPtr& body, const ExprPtr& increment, const ForStatement* counted = nullptr)
                    {
                        // A table tracked until now may be written by a later turn before an earlier read
                        untrackAll();

                        const auto firstNode = static_cast<ValueId>(ir.nodes.size());
                        const size_t firstStore = ir.stores.size();

                        std::set<std::string> assigned;
                        assignedIn(condition, assigned);
                        assignedIn(body, assigned);
                        assignedIn(increment, assigned);

                        const size_t depth = env.scopes.size();
                        const std::vector<HeaderPhi> headers = openHeaderPhis(assigned, depth);

                        if (condition)
                            expr(condition);

                        const std::optional<OpenRange> range = counted ? countedLoop(*counted, headers, firstNode, firstStore) : std::nullopt;

                        if (range)
                            ranges.push_back(*range);

                        Env exit = env;

                        loops.push_back(Loop{depth, {}, {}});
                        stmt(body);
                        Loop done = std::move(loops.back());
                        loops.pop_back();

                        if (range)
                            ranges.pop_back();

                        std::vector<Env> back;

                        if (increment)
                        {
                            // A continue goes through the increment
                            std::vector<Env> ends{env};
                            ends.insert(ends.end(), done.continues.begin(), done.continues.end());
                            env = join(ends, depth);
                            expr(increment);
                            back.push_back(env);
                        }
                        else
                        {
                            back.push_back(env);
                            back.insert(back.end(), done.continues.begin(), done.continues.end());
                        }

                        closeHeaderPhis(headers, back);

                        // A local a closure assigns may have been changed by a call of it before the next turn,
                        // whatever the body last gave it
                        for (const auto& h : headers)
                        {
                            if (closureAssigned.count(h.name))
                                ir.nodes[h.phi].in.push_back(make(Op::Unknown, {}, nullptr));
                        }

                        // What the loop made, its increment included: a write among them may change t's length
                        if (range)
                        {
                            CountedLoop& made = ir.countedLoops[range->loopId - 1];
                            made.firstNode = firstNode;
                            made.endNode = static_cast<ValueId>(ir.nodes.size());
                            made.firstStore = firstStore;
                            made.endStore = ir.stores.size();
                        }

                        std::vector<Env> outs{exit};
                        outs.insert(outs.end(), done.breaks.begin(), done.breaks.end());
                        env = join(outs, depth);
                    }

                    // A phi at the loop's header for each local of the scopes open at it (`depth`) that the
                    // loop assigns, in the innermost scope that binds it. Fed for now by what the local held
                    // before the loop
                    std::vector<HeaderPhi> openHeaderPhis(const std::set<std::string>& assigned, size_t depth)
                    {
                        std::vector<HeaderPhi> headers;

                        for (const auto& name : assigned)
                        {
                            for (size_t s = depth; s-- > 0;)
                            {
                                auto it = env.scopes[s].find(name);

                                if (it == env.scopes[s].end())
                                    continue;

                                escape(it->second);

                                const ValueId p = make(Op::Phi, {it->second}, nullptr);
                                it->second = p;
                                headers.push_back({s, name, p});
                                break;
                            }
                        }

                        return headers;
                    }

                    // Each header phi fed by what its local holds where the loop goes back to its header
                    // (`back`: the end of the body, each continue), each value once
                    void closeHeaderPhis(const std::vector<HeaderPhi>& headers, const std::vector<Env>& back)
                    {
                        for (const auto& h : headers)
                        {
                            for (const auto& b : back)
                            {
                                if (not b.live or h.scope >= b.scopes.size())
                                    continue;

                                auto it = b.scopes[h.scope].find(h.name);

                                if (it == b.scopes[h.scope].end())
                                    continue;

                                auto& in = ir.nodes[h.phi].in;

                                if (std::find(in.begin(), in.end(), it->second) != in.end() or it->second == h.phi)
                                    continue;

                                escape(it->second);
                                ir.nodes[h.phi].in.push_back(it->second);
                            }
                        }
                    }

                    // What an expression was built to, NoValue when it was not built
                    ValueId builtTo(const ExprPtr& e) const
                    {
                        auto it = e ? ir.valueOf.find(e.get()) : ir.valueOf.end();
                        return it == ir.valueOf.end() ? NoValue : it->second;
                    }

                    // `for (var i = 0; i < B; i++)`, its condition built: B `len(t)` or a local given it before the loop,
                    // the increment `i++`, `++i` or `i += 1`, i assigned nowhere else in the loop and t not at all.
                    // In its body, i is then an index of t, as long as nothing changes t's length: which the body
                    // may do is only known once the program is evaluated. The loop gets its CountedLoop; nullopt
                    // for any other loop
                    std::optional<OpenRange> countedLoop(const ForStatement& f, const std::vector<HeaderPhi>& headers, ValueId firstNode,
                                                         size_t firstStore)
                    {
                        if (not f.initializer or f.initializer->kind() != AstKind::VariableStatement)
                            return std::nullopt;

                        auto init = std::static_pointer_cast<VariableStatement>(f.initializer);
                        const std::string& i = init->name.text;

                        if (not isIntAtom(init->expr, 0) or not countsUp(f.increment, i))
                            return std::nullopt;

                        std::set<std::string> assigned;
                        assignedIn(f.condition, assigned);
                        assignedIn(f.body, assigned);

                        if (assigned.count(i))
                            return std::nullopt;

                        // The counter: its header phi, first given the 0
                        auto counter = std::find_if(headers.begin(), headers.end(), [&](const HeaderPhi& h) { return h.name == i; });

                        if (counter == headers.end() or ir.nodes[counter->phi].in.empty() or ir.nodes[counter->phi].in[0] != builtTo(init->expr))
                            return std::nullopt;

                        if (not f.condition or f.condition->kind() != AstKind::BinaryExpression)
                            return std::nullopt;

                        auto c = std::static_pointer_cast<BinaryExpression>(f.condition);

                        if (c->op.type != TokenType::INF or builtTo(c->leftExpr) != counter->phi)
                            return std::nullopt;

                        // A local given `len(t)` is that call's node
                        const ValueId bound = builtTo(c->rightExpr);

                        if (bound == NoValue)
                            return std::nullopt;

                        const Node& measured = ir.nodes[bound];

                        if (measured.op != Op::Native or (measured.name != "len" and measured.name != "__len") or measured.in.size() != 1)
                            return std::nullopt;

                        // Measured before the loop: what ran since may have changed t's length
                        if (bound < firstNode and not nothingWritesSince(bound, firstNode, firstStore))
                            return std::nullopt;

                        const ValueId t = measured.in[0];

                        // Assigned in the loop, t is a header phi
                        if (std::any_of(headers.begin(), headers.end(), [&](const HeaderPhi& h) { return h.phi == t; }))
                            return std::nullopt;

                        ir.countedLoops.emplace_back();
                        return OpenRange{t, counter->phi, static_cast<uint32_t>(ir.countedLoops.size())};
                    }

                    // A length measured at `bound` still holds at `firstNode`, where a loop starts: both in the same turn of
                    // the loops open around them, and nothing between that may write (a call, a native that is not read
                    // only, a store, code not followed, a closure made). A loop between is in the nodes between
                    bool nothingWritesSince(ValueId bound, ValueId firstNode, size_t firstStore) const
                    {
                        if (madeAt[bound].loops != loops.size() or madeAt[bound].stores != firstStore or madeAt[bound].unknowns != unknownMarks)
                            return false;

                        for (ValueId v = bound + 1; v < firstNode; ++v)
                        {
                            const Node& n = ir.nodes[v];

                            switch (n.op)
                            {
                                case Op::Call:
                                case Op::Unknown:
                                    return false;

                                case Op::Native:
                                    if (n.name != "len" and n.name != "__len" and not natives.readOnly(n.name))
                                        return false;

                                    break;

                                case Op::Literal:
                                    if (locs.siteKind(n.site) == SiteKind::Closure)
                                        return false;

                                    break;

                                default:
                                    break;
                            }
                        }

                        return true;
                    }

                    // A read `t[i]` in the body of a counted loop over t, i its counter: marked with t and the loop
                    void markInRange(ValueId read, ValueId base, ValueId index)
                    {
                        // A new read only: a field tracked is the value written
                        if (read + 1 != ir.nodes.size() or ir.nodes[read].op != Op::Field)
                            return;

                        for (auto r = ranges.rbegin(); r != ranges.rend(); ++r)
                        {
                            if (r->list == base and r->counter == index)
                            {
                                ir.nodes[read].inRangeOf = base;
                                ir.nodes[read].loopId = r->loopId;
                                return;
                            }
                        }
                    }

                    ValueId literal(const std::shared_ptr<List>& list)
                    {
                        const ValueId made = newSite(list.get(), list->braceForm or list->hasExplicitKeys ? SiteKind::Table : SiteKind::List);

                        // Tracked when every entry has a name for a key, outside any loop
                        bool named = tracking and loops.empty();
                        std::map<KeyId, ValueId> fields;

                        for (const auto& entry : listOf(list->entries))
                        {
                            KeyId key = Locations::AnyKey;

                            if (entry.explicitKey)
                            {
                                if (entry.key and entry.key->kind() == AstKind::Var)
                                    key = nameKey(std::static_pointer_cast<Var>(entry.key)->name.text);
                                else if (entry.key)
                                    key = keyOf(expr(entry.key));
                            }
                            else
                            {
                                // A list's entry: an integer index, which no name is (t[0] is
                                // not t["0"]), any key as an integer index read is
                                named = false;
                            }

                            if (not isNameKey(key))
                                named = false;

                            const ValueId value = entry.value ? expr(entry.value) : constant("none", nullptr);
                            fields[key] = value;

                            const Op op = ir.nodes[value].op;

                            if (op != Op::Const and op != Op::Pure)
                            {
                                escape(value);
                                ir.stores.push_back(Store{made, key, value});
                            }
                            else
                                ir.entries.push_back(Store{made, key, value});
                        }

                        if (named)
                            env.fields[made] = std::move(fields);
                        else
                            escaped.insert(made);

                        return made;
                    }

                    ValueId call(const std::shared_ptr<CallExpression>& c)
                    {
                        const auto args = listOf(c->args);

                        if (c->caller and c->caller->kind() == AstKind::Var)
                        {
                            const std::string name = std::static_pointer_cast<Var>(c->caller)->name.text;

                            if (not local(name))
                                return namedCall(c, name, args);
                        }

                        // A value called (a local, a method, an expression): what it is handed is its
                        // arguments and its receiver, or the value called
                        ValueId callee;
                        ValueId handed;

                        if (c->caller and c->caller->kind() == AstKind::Get)
                        {
                            auto g = std::static_pointer_cast<Get>(c->caller);
                            handed = expr(g->object);

                            // A list's own method is no class's: under that name a call may run
                            // either, so it is the call of a value unknown
                            if (classes and not natives.isListMethod(g->name.text))
                            {
                                auto method = classes->methods.find(g->name.text);

                                if (method != classes->methods.end())
                                    return methodCall(c, handed, method->second, args);
                            }

                            callee = readField(handed, nameKey(g->name.text), g.get());
                            ir.valueOf[g.get()] = callee;
                        }
                        else
                        {
                            callee = c->caller ? expr(c->caller) : constant("none", nullptr);
                            handed = callee;
                        }

                        std::vector<ValueId> in = argumentsOf(args);
                        in.push_back(handed);

                        for (auto v : in)
                            escape(v);

                        const ValueId made = make(Op::Call, std::move(in), c.get());

                        if (not c->caller or c->caller->kind() != AstKind::Get)
                            ir.nodes[made].callee = handed;

                        return made;
                    }

                    // The receiver is the first thing every method it may be is handed
                    ValueId methodCall(const std::shared_ptr<CallExpression>& c, ValueId receiver, const std::vector<std::string>& functions,
                                       const std::vector<ExprPtr>& args)
                    {
                        std::vector<ValueId> in = argumentsOf(args);
                        in.insert(in.begin(), receiver);

                        for (auto v : in)
                            escape(v);

                        std::vector<ValueId> results;

                        for (const auto& function : functions)
                            results.push_back(make(Op::Call, in, c.get(), function));

                        return results.size() == 1 ? results.front() : phi(results, c.get());
                    }

                    // A new table, handed to `init` when the class has one
                    ValueId construct(const std::shared_ptr<CallExpression>& c, const std::string& name, const std::vector<ExprPtr>& args)
                    {
                        std::vector<ValueId> in = argumentsOf(args);
                        const ValueId made = newSite(c.get(), SiteKind::Instance, name);
                        in.insert(in.begin(), made);

                        for (auto v : in)
                            escape(v);

                        if (classes->withInit.count(name))
                            make(Op::Call, std::move(in), c.get(), ClassModel::functionOf(name, "init"));

                        return made;
                    }

                    ValueId namedCall(const std::shared_ptr<CallExpression>& c, const std::string& name, const std::vector<ExprPtr>& args)
                    {
                        if (classes and classes->classes.count(name))
                            return construct(c, name, args);

                        const NativeKindFacts facts = factsOf(isNotDefined(name) ? natives.kindOf(name) : NativeKind::None);

                        if (facts.returns == Returns::FieldOrDefault)
                        {
                            // lookup(t, k, d): the field, or the default
                            const ValueId table = args.size() > 0 ? expr(args[0]) : constant("none", nullptr);
                            const KeyId key = args.size() > 1 ? keyOf(expr(args[1])) : Locations::AnyKey;

                            // The default runs before the field is read: a field tracked is read after it
                            // (it may write the table or end its tracking); a field not tracked cannot
                            // become so, its node is made first
                            const bool after = isNameKey(key) and isTracked(table);
                            ValueId field = after ? 0 : readField(table, key, c.get());

                            std::vector<ValueId> rest;

                            for (size_t i = 2; i < args.size(); ++i)
                                rest.push_back(expr(args[i]));

                            if (after)
                                field = readField(table, key, c.get());

                            return rest.empty() ? field : phi({field, rest[0]}, c.get());
                        }

                        std::vector<ValueId> in = argumentsOf(args);

                        // A native returning a value of its own keeps none of what it is handed: a table
                        // handed to it stays tracked
                        if (facts.returns != Returns::Fresh)
                        {
                            for (auto v : in)
                                escape(v);
                        }

                        if (facts.returns == Returns::Unknown)
                            return make(Op::Call, std::move(in), c.get(), name);

                        const ValueId made = make(Op::Native, in, c.get(), name);

                        switch (facts.stored)
                        {
                            case Stored::Nothing:
                                break;

                            case Stored::Argument1:
                                if (in.size() > 1)
                                    writeField(in[0], Locations::AnyKey, in[1]);

                                break;

                            case Stored::Argument2:
                                if (in.size() > 2)
                                    writeField(in[0], Locations::AnyKey, in[2]);

                                break;

                            case Stored::HoldingsOfArgument1:
                                if (in.size() > 1)
                                    writeField(in[0], Locations::AnyKey, readField(in[1], Locations::AnyKey, c.get()));

                                break;
                        }

                        return made;
                    }

                    ValueId pure(std::vector<ValueId> in, const void* origin)
                    {
                        for (auto v : in)
                            escape(v);

                        return make(Op::Pure, std::move(in), origin);
                    }

                    // What a `t.n++` leaves: the read its value `t.n + 1` made first, `written` if none
                    ValueId valueRead(const ExprPtr& value, ValueId written)
                    {
                        if (not value or value->kind() != AstKind::BinaryExpression)
                            return written;

                        auto it = ir.valueOf.find(std::static_pointer_cast<BinaryExpression>(value)->leftExpr.get());
                        return it == ir.valueOf.end() ? written : it->second;
                    }

                    ValueId expr(const ExprPtr& e)
                    {
                        if (not e)
                            return constant("none", nullptr);

                        const ValueId v = value(e);
                        ir.valueOf[e.get()] = v;
                        return v;
                    }

                    ValueId value(const ExprPtr& e)
                    {
                        switch (e->kind())
                        {
                            case AstKind::Atom:
                            {
                                const auto& value = std::static_pointer_cast<Atom>(e)->value;
                                return constant(value.isLitteral() ? "\"" + value.toString() + "\"" : value.toString(), e.get());
                            }

                            case AstKind::NoneAtom:
                                return constant("none", e.get());

                            case AstKind::Var:
                                return read(std::static_pointer_cast<Var>(e)->name.text, e.get());

                            case AstKind::Assign:
                            {
                                auto a = std::static_pointer_cast<Assign>(e);
                                const ValueId v = expr(a->expr);

                                // A typed name converts what it is given, as the compiler does: a local's
                                // type, or a top-level var's of the program
                                const TypedNames* names = local(a->name.text) ? &typedLocals : typedGlobals;

                                if (names)
                                {
                                    const auto typed = names->find(a->name.text);

                                    if (typed != names->end())
                                        convertedBy(v, typed->second);
                                }

                                assign(a->name.text, v);
                                return v;
                            }

                            case AstKind::PreFixExpression:
                            case AstKind::PostFixExpression:
                            {
                                const bool pre = e->kind() == AstKind::PreFixExpression;
                                const std::string name = pre ? std::static_pointer_cast<PreFixExpression>(e)->name.text :
                                                               std::static_pointer_cast<PostFixExpression>(e)->name.text;

                                const ValueId old = read(name, e.get());
                                const ValueId next = pure({old}, e.get());
                                assign(name, next);
                                return pre ? next : old;
                            }

                            case AstKind::BinaryExpression:
                            {
                                auto b = std::static_pointer_cast<BinaryExpression>(e);
                                const ValueId l = expr(b->leftExpr);
                                const ValueId r = expr(b->rightExpr);
                                return pure({l, r}, e.get());
                            }

                            case AstKind::LogicExpression:
                            {
                                // Its right side runs or not: what it assigns is joined, its value is one side
                                auto l = std::static_pointer_cast<LogicExpression>(e);
                                const ValueId left = expr(l->leftExpr);
                                Env skipped = env;
                                const ValueId right = expr(l->rightExpr);
                                env = join({skipped, env}, env.scopes.size());
                                return phi({left, right}, e.get());
                            }

                            case AstKind::UnaryExpression:
                                return pure({expr(std::static_pointer_cast<UnaryExpression>(e)->expr)}, e.get());

                            case AstKind::CompoundAtom:
                                return expr(std::static_pointer_cast<CompoundAtom>(e)->expr);

                            case AstKind::CallExpression:
                                return call(std::static_pointer_cast<CallExpression>(e));

                            case AstKind::Get:
                            {
                                auto g = std::static_pointer_cast<Get>(e);
                                const ValueId base = expr(g->object);
                                return readField(base, nameKey(g->name.text), e.get());
                            }

                            case AstKind::IndexGet:
                            {
                                auto g = std::static_pointer_cast<IndexGet>(e);
                                const ValueId base = expr(g->object);
                                const ValueId index = expr(g->index);
                                const ValueId read = readField(base, keyOf(index), e.get());
                                markInRange(read, base, index);
                                return read;
                            }

                            case AstKind::Set:
                            {
                                auto s = std::static_pointer_cast<Set>(e);
                                const ValueId base = expr(s->object);
                                const ValueId v = expr(s->value);
                                writeField(base, nameKey(s->name.text), v);
                                return s->postfix ? valueRead(s->value, v) : v;
                            }

                            case AstKind::IndexSet:
                            {
                                auto s = std::static_pointer_cast<IndexSet>(e);
                                const ValueId base = expr(s->object);
                                const KeyId key = keyOf(expr(s->index));
                                const ValueId v = expr(s->value);
                                writeField(base, key, v);
                                return s->postfix ? valueRead(s->value, v) : v;
                            }

                            case AstKind::List:
                                return literal(std::static_pointer_cast<List>(e));

                            case AstKind::This:
                                if (inMethod)
                                    return self;

                                markUnknown();
                                return make(Op::Unknown, {}, e.get());

                            case AstKind::AnonymousFunction:
                            {
                                auto f = std::static_pointer_cast<AnonymousFunction>(e);
                                return makeClosure(e.get(), f->parameters, f->body, f.get(), nullptr);
                            }

                            default:
                                // Any other expression is not followed
                                markUnknown();
                                return make(Op::Unknown, {}, e.get());
                        }
                    }

                    void stmt(const StatementPtr& s)
                    {
                        if (not s)
                            return;

                        switch (s->kind())
                        {
                            case AstKind::ExpressionStatement:
                                expr(std::static_pointer_cast<ExpressionStatement>(s)->expr);
                                return;

                            case AstKind::VariableStatement:
                            {
                                auto v = std::static_pointer_cast<VariableStatement>(s);
                                const ValueId value = v->expr ? expr(v->expr) : constant("none", nullptr);

                                convertedBy(value, v->type);

                                if (v->type and not env.scopes.empty())
                                    typedLocals[v->name.text] = v->type;

                                // At the top level of a file: a global of the program, then its kept fills
                                if (env.scopes.empty())
                                {
                                    escape(value);
                                    ir.defines.emplace_back(v->name.text, value);

                                    for (const auto& fill : v->keptFills)
                                        stmt(fill);
                                }
                                else
                                    bind(env.scopes.back(), v->name.text, value);

                                return;
                            }

                            case AstKind::FunctionStatement:
                            {
                                // One of the top level is built of its own; one inside is a closure
                                if (env.scopes.empty())
                                    return;

                                auto f = std::static_pointer_cast<FunctionStatement>(s);
                                makeClosure(f.get(), f->parameters, f->body, nullptr, f.get());
                                return;
                            }

                            case AstKind::ClassStatement:
                                // Its methods are built of their own
                                if (classes and env.scopes.empty())
                                    return;

                                markUnknown();
                                return;

                            case AstKind::BlockStatement:
                            {
                                env.scopes.emplace_back();

                                for (const auto& b : listOf(std::static_pointer_cast<BlockStatement>(s)->statements))
                                    stmt(b);

                                env.scopes.pop_back();
                                return;
                            }

                            case AstKind::IfStatement:
                            {
                                auto i = std::static_pointer_cast<IfStatement>(s);
                                expr(i->condition);

                                Env before = env;
                                stmt(i->thenBranch);
                                Env then = std::move(env);

                                env = std::move(before);
                                stmt(i->elseBranch);

                                env = join({then, env}, env.scopes.size());
                                return;
                            }

                            case AstKind::WhileStatement:
                            {
                                auto w = std::static_pointer_cast<WhileStatement>(s);
                                loop(w->condition, w->body, nullptr);
                                return;
                            }

                            case AstKind::ForStatement:
                            {
                                auto f = std::static_pointer_cast<ForStatement>(s);
                                env.scopes.emplace_back();
                                stmt(f->initializer);
                                loop(f->condition, f->body, f->increment, f.get());
                                env.scopes.pop_back();
                                return;
                            }

                            case AstKind::ForInStatement:
                            {
                                // Its variable takes the entries of a list or the keys of a table
                                auto f = std::static_pointer_cast<ForInStatement>(s);
                                const ValueId of = expr(f->iterable);

                                env.scopes.emplace_back();
                                bind(env.scopes.back(), f->varName.text, readField(of, Locations::AnyKey, f->iterable.get()));
                                loop(nullptr, f->body, nullptr);
                                env.scopes.pop_back();
                                return;
                            }

                            case AstKind::ReturnStatement:
                            {
                                auto r = std::static_pointer_cast<ReturnStatement>(s);
                                const ValueId v = r->value ? expr(r->value) : constant("none", nullptr);

                                if (r->value)
                                    convertedBy(v, returnType);

                                escape(v);
                                ir.returns.push_back(v);
                                env.live = false;
                                return;
                            }

                            case AstKind::BreakStatement:
                            case AstKind::ContinueStatement:
                            {
                                if (env.live and not loops.empty())
                                {
                                    auto& to = s->kind() == AstKind::BreakStatement ? loops.back().breaks : loops.back().continues;
                                    to.push_back(env);
                                }

                                env.live = false;
                                return;
                            }

                            case AstKind::DPrintStatement:
                                markUnknown(expr(std::static_pointer_cast<DPrintStatement>(s)->expr));
                                return;

                            default:
                                return;
                        }
                    }
                };
            }

            BodyIR buildFunction(const FunctionStatement& f, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                                 const NativeFacts& natives, const ClassModel* classes, const TypedNames* typedGlobals)
            {
                return Builder(locs, isNotDefined, natives, classes, typedGlobals).function(f);
            }

            BodyIR buildMethod(const FunctionStatement& f, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                               const NativeFacts& natives, const ClassModel* classes, const TypedNames* typedGlobals,
                               const std::string& className)
            {
                return Builder(locs, isNotDefined, natives, classes, typedGlobals).function(f, Receiver::This, className);
            }

            BodyIR buildTopLevel(const std::shared_ptr<Statement>& s, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                                 const NativeFacts& natives, const ClassModel* classes, const TypedNames* typedGlobals)
            {
                return Builder(locs, isNotDefined, natives, classes, typedGlobals).topLevel(s);
            }

            BodyIR buildClosure(const AnonymousFunction& f, const std::vector<std::string>& captured, Locations& locs,
                                const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                                const ClassModel* classes, const TypedNames* typedGlobals)
            {
                return Builder(locs, isNotDefined, natives, classes, typedGlobals).closure(f.parameters, {}, nullptr, f.body, captured);
            }

            BodyIR buildClosure(const FunctionStatement& f, const std::vector<std::string>& captured, Locations& locs,
                                const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                                const ClassModel* classes, const TypedNames* typedGlobals)
            {
                return Builder(locs, isNotDefined, natives, classes, typedGlobals).closure(f.parameters, f.parameterTypes, f.returnType, f.body, captured);
            }
        }
    }
}
