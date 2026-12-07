#include "stdafx.h"

#include "summaries.h"

#include "graph.h"

#include "Interpreter/expression.h"

#include <algorithm>
#include <deque>
#include <sstream>
#include <utility>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            namespace
            {
                using LocSet = std::vector<LocId>;  // sorted, unique

                void join(Idempotence& into, const Idempotence& from)
                {
                    into.shape = into.shape and from.shape;
                    into.needsParams.insert(from.needsParams.begin(), from.needsParams.end());
                    into.needsGlobals.insert(from.needsGlobals.begin(), from.needsGlobals.end());
                }

                bool edgeLess(const Edge& a, const Edge& b)
                {
                    return a.at < b.at or (a.at == b.at and a.value < b.value);
                }

                bool edgeSame(const Edge& a, const Edge& b)
                {
                    return a.at == b.at and a.value == b.value;
                }

                void sortUniqueEdges(std::vector<Edge>& edges)
                {
                    std::sort(edges.begin(), edges.end(), edgeLess);
                    edges.erase(std::unique(edges.begin(), edges.end(), edgeSame), edges.end());
                }

                uint32_t arityOf(const BodyIR& body)
                {
                    uint32_t arity = 0;

                    for (const auto& n : body.nodes)
                    {
                        if (n.op == Op::Param)
                            arity = std::max(arity, n.param + 1);
                    }

                    return arity;
                }

                // Two summaries joined: each part the union, a write idempotent only when it is in both
                Summary joined(const Summary& a, const Summary& b)
                {
                    Summary out;
                    out.arity = std::max(a.arity, b.arity);

                    out.returns = a.returns;
                    out.returns.insert(out.returns.end(), b.returns.begin(), b.returns.end());
                    sortUnique(out.returns);

                    std::map<LocId, Idempotence> writes;

                    for (const auto* s : {&a, &b})
                    {
                        for (const auto& w : s->writes)
                        {
                            auto it = writes.find(w.at);

                            if (it == writes.end())
                                writes.emplace(w.at, w.idempotence);
                            else
                                join(it->second, w.idempotence);
                        }
                    }

                    for (auto& [at, idempotence] : writes)
                        out.writes.push_back(Write{at, std::move(idempotence)});

                    out.edges = a.edges;
                    out.edges.insert(out.edges.end(), b.edges.begin(), b.edges.end());
                    sortUniqueEdges(out.edges);

                    out.valueEdges = a.valueEdges;
                    out.valueEdges.insert(out.valueEdges.end(), b.valueEdges.begin(), b.valueEdges.end());
                    sortUniqueEdges(out.valueEdges);

                    out.reads = a.reads;
                    out.reads.insert(b.reads.begin(), b.reads.end());
                    out.rebinds = a.rebinds;
                    out.rebinds.insert(b.rebinds.begin(), b.rebinds.end());
                    out.unknown = a.unknown or b.unknown;
                    out.wide = a.wide or b.wide;

                    out.escapes = a.escapes;
                    out.escapes.insert(out.escapes.end(), b.escapes.begin(), b.escapes.end());
                    sortUnique(out.escapes);
                    out.reachesAnything = a.reachesAnything or b.reachesAnything;

                    // The values of the later evaluation: it read the summaries the earlier one did, grown
                    out.valueLocs = b.valueLocs;
                    out.callWrites = b.callWrites;
                    return out;
                }

                // A summary of a cycle past MaxCycleSummaryEntries, or joined with a wide one, made wide: it writes
                // and returns anything, as a statement read as anything does. Nothing is bigger, so the cycle ends
                void widenIfTooBig(Summary& s, Locations& locs)
                {
                    if (not s.wide and s.writes.size() + s.edges.size() <= MaxCycleSummaryEntries)
                        return;

                    s.wide = true;
                    s.unknown = true;
                    s.writes = {Write{locs.unknown(), {}}};
                    s.edges.clear();
                    s.valueEdges.clear();
                    s.returns = {locs.unknown()};
                }

                // One evaluation of one body
                class BodyEvaluation
                {
                public:
                    BodyEvaluation(Locations& locs, const std::map<std::string, Summary>& summaries,
                                   const std::function<bool(const std::string&)>& followed,
                                   const std::function<bool(const std::string&)>& defined, const NativeFacts& natives, const BodyIR& body) :
                        locs(locs), summaries(summaries), followed(followed), defined(defined), natives(natives), body(body),
                        pts(body.nodes.size()), noneSet{locs.noneValue()}, unknownSet{locs.unknown()}
                    {
                    }

                    // In this order: the points-to sets; then effects(), which finds every write, makes
                    // `written` of them, and only then the store edges (newLeaves reads `written`); then the
                    // summary but its writes; decideWrites last, which decides each write by `written` and
                    // adds it to the summary
                    Summary evaluate(size_t& collapsed)
                    {
                        findCalledArguments();

                        // The points-to sets: evaluated in id order, again until none grows (the loop phis)
                        bool grew = true;

                        while (grew)
                        {
                            grew = false;

                            for (ValueId v = 0; v < body.nodes.size(); ++v)
                                grew = grow(v, value(v)) or grew;
                        }

                        collapsed += collapsedValues.size();

                        effects();

                        Summary out;
                        out.arity = arityOf(body);
                        out.reads = std::move(reads);
                        out.rebinds = std::move(rebinds);
                        out.unknown = unknown;

                        for (auto r : body.returns)
                            out.returns.insert(out.returns.end(), pts[r].begin(), pts[r].end());

                        // A function that ends without a return gives none there
                        if (body.endsWithoutReturn)
                            out.returns.push_back(locs.noneValue());

                        sortUnique(out.returns);

                        out.edges = std::move(edges);
                        sortUniqueEdges(out.edges);
                        out.valueEdges = std::move(valueEdges);
                        sortUniqueEdges(out.valueEdges);

                        sortUnique(escapes);
                        out.escapes = std::move(escapes);
                        out.reachesAnything = reachesAnything;

                        decideWrites(out);
                        out.countedLoopWrites = countedLoopWrites();
                        out.callWrites = callWrites();
                        out.valueLocs = std::move(pts);
                        return out;
                    }

                private:
                    // A write found, its idempotence decided once every write of the body is known
                    struct Pending
                    {
                        enum class From : uint8_t { Store, Call, NeverIdempotent };

                        LocId at;
                        From from;
                        size_t store = 0;        // Store: its index in the body's stores
                        ValueId call = 0;        // Call: the call node
                        Idempotence callee;      // Call: the callee's, its params not yet put in place
                        ValueId node = NoValue;  // Of a store, and of what the body writes as a whole: NoValue; else the node that writes
                    };

                    Locations& locs;
                    const std::map<std::string, Summary>& summaries;
                    const std::function<bool(const std::string&)>& followed;
                    const std::function<bool(const std::string&)>& defined;
                    const NativeFacts& natives;
                    const BodyIR& body;

                    std::vector<LocSet> pts;
                    std::set<ValueId> collapsedValues;

                    std::vector<Pending> pending;
                    LocSet written;  // every location the body writes, known once effects() has collected them
                    std::vector<Edge> edges;
                    std::vector<Edge> valueEdges;  // Those of a value only
                    std::set<std::string> reads;
                    std::set<std::string> rebinds;
                    bool unknown = false;

                    // What code not followed may reach (Summary::escapes), and whether that is not known
                    LocSet escapes;
                    bool reachesAnything = false;

                    // By call node of a native that calls arguments (NativeFacts::callArgumentsOf): by operand, what
                    // it is called with, empty for an operand it does not call
                    std::unordered_map<ValueId, std::vector<std::vector<std::pair<size_t, Given>>>> calledArguments;

                    // What a callee's parameters are at a call, by parameter: what it may be, and the value of this
                    // body it is (the leaves of which name the keys of a field named by it), NoValue for none. Made
                    // in place and never moved: a parameter may point into `owned`
                    struct Binding
                    {
                        std::vector<const LocSet*> params;
                        std::vector<ValueId> values;
                        std::deque<LocSet> owned;  // The sets of parameters that are no value of the body
                    };

                    const LocSet noneSet;
                    const LocSet unknownSet;

                    // What a call of a value or an argument a native calls may run: closures this body makes and
                    // functions followed, with their summaries; `other` when it may be anything else
                    struct Runs
                    {
                        std::vector<std::pair<const MadeClosure*, const Summary*>> closures;
                        std::vector<const Summary*> functions;
                        std::vector<std::string> functionNames;
                        std::vector<const MadeClosure*> notFollowed;  // Closures of the body among `other`: too big, or not summed up
                        bool other = false;
                    };

                    bool isUnknown(LocId l) const { return locs.rootKind(l) == RootKind::Unknown; }
                    bool isValueOnly(LocId l) const { return locs.isValueOnly(l); }

                    // A field of a location; the unknown has no fields of its own, it is all of them. Not of a
                    // value only: it has none, callers skip it
                    LocId childOf(LocId l, KeyId k) { return isUnknown(l) ? locs.unknown() : locs.child(l, k); }

                    // What code not followed may reach from a location: of a slot, the objects that hold it, all
                    // reachable from them included. Neither a value only nor `?`, all that escaped already
                    void escape(LocId l)
                    {
                        if (isValueOnly(l) or isUnknown(l))
                            return;

                        escapes.push_back(locs.depth(l) > 0 ? locs.parent(l) : l);
                    }

                    // A set that names `?` is `?`: what else it named escapes, `?` stands for it from then on
                    void normalize(LocSet& s)
                    {
                        sortUnique(s);

                        for (auto l : s)
                        {
                            if (isUnknown(l))
                            {
                                for (auto other : s)
                                    escape(other);

                                s = {locs.unknown()};
                                return;
                            }
                        }
                    }

                    // The points-to set of `v` grown by `next`; past MaxLocsPerValue objects it is the unknown
                    bool grow(ValueId v, LocSet next)
                    {
                        LocSet& cur = pts[v];

                        // `?` already: what it would have named besides escapes, `?` stands for it
                        if (cur.size() == 1 and isUnknown(cur[0]))
                        {
                            for (auto l : next)
                                escape(l);

                            return false;
                        }

                        next.insert(next.end(), cur.begin(), cur.end());
                        normalize(next);

                        const auto values = std::count_if(next.begin(), next.end(), [this](LocId l) { return isValueOnly(l); });

                        if (next.size() - static_cast<size_t>(values) > MaxLocsPerValue)
                        {
                            for (auto l : next)
                                escape(l);

                            next = {locs.unknown()};
                            collapsedValues.insert(v);
                        }

                        if (next == cur)
                            return false;

                        cur = std::move(next);
                        return true;
                    }

                    const Summary* calleeOf(const Node& n) const
                    {
                        if (n.op != Op::Call or n.name.empty() or not followed(n.name))
                            return nullptr;

                        auto it = summaries.find(n.name);
                        return it == summaries.end() ? nullptr : &it->second;
                    }

                    // A call not followed that runs code of the program (a value, a function not followed):
                    // that code may reach any global. A name the program does not define is an engine native,
                    // which sees only what it is handed
                    bool runsProgramCode(const Node& n) const
                    {
                        return n.name.empty() or followed(n.name) or defined(n.name);
                    }

                    // A native's list or table: which of the two is not known
                    LocId siteOf(const Node& n) { return locs.site(n.origin ? n.origin : static_cast<const void*>(&n), SiteKind::Native); }

                    // Every location of every operand of a node
                    LocSet operandLocs(const Node& n) const
                    {
                        LocSet all;

                        for (auto in : n.in)
                            all.insert(all.end(), pts[in].begin(), pts[in].end());

                        sortUnique(all);
                        return all;
                    }

                    LocSet argument(const Node& n, size_t i) const { return i < n.in.size() ? pts[n.in[i]] : LocSet{}; }

                    ValueId idOf(const Node& n) const { return static_cast<ValueId>(&n - body.nodes.data()); }

                    // Every location of every operand a call hands: of a native that calls arguments, not those it
                    // only calls (it keeps nothing of them)
                    LocSet handedLocs(const Node& n) const
                    {
                        auto called = calledArguments.find(idOf(n));

                        if (called == calledArguments.end())
                            return operandLocs(n);

                        LocSet all;

                        for (size_t i = 0; i < n.in.size(); ++i)
                        {
                            if (i >= called->second.size() or called->second[i].empty())
                                all.insert(all.end(), pts[n.in[i]].begin(), pts[n.in[i]].end());
                        }

                        sortUnique(all);
                        return all;
                    }

                    // The calls of natives that call an argument, a name the program does not define
                    void findCalledArguments()
                    {
                        for (ValueId v = 0; v < body.nodes.size(); ++v)
                        {
                            const Node& n = body.nodes[v];

                            if (n.op != Op::Call or n.name.empty() or followed(n.name) or defined(n.name))
                                continue;

                            std::vector<std::vector<std::pair<size_t, Given>>> called(n.in.size());
                            bool any = false;

                            for (size_t i = 0; i < n.in.size(); ++i)
                            {
                                called[i] = natives.callArgumentsOf(n.name, i);
                                any = any or not called[i].empty();
                            }

                            if (any)
                                calledArguments.emplace(v, std::move(called));
                        }
                    }

                    // The closure this body makes at a location, nullptr for any other
                    const MadeClosure* closureAt(LocId l) const
                    {
                        if (locs.depth(l) > 0 or locs.rootKind(l) != RootKind::Site)
                            return nullptr;

                        for (const auto& c : body.closures)
                        {
                            if (c.site == l)
                                return &c;
                        }

                        return nullptr;
                    }

                    // What a call of a value that may be `called` runs. `byName`: a function followed, read by its
                    // name, is one it runs too. Calling none stops the script: it runs nothing
                    Runs runsOf(const LocSet& called, bool byName) const
                    {
                        Runs runs;
                        runs.other = called.empty();

                        for (auto l : called)
                        {
                            if (locs.rootKind(l) == RootKind::None)
                                continue;

                            if (const MadeClosure* c = closureAt(l))
                            {
                                auto it = summaries.find(c->name);

                                if (it != summaries.end() and not it->second.wide)
                                {
                                    runs.closures.emplace_back(c, &it->second);
                                    continue;
                                }

                                runs.notFollowed.push_back(c);
                            }

                            if (byName and locs.depth(l) == 0 and locs.rootKind(l) == RootKind::Global and followed(locs.nameOfRoot(l)))
                            {
                                auto it = summaries.find(locs.nameOfRoot(l));

                                if (it != summaries.end() and not it->second.wide)
                                {
                                    runs.functions.push_back(&it->second);
                                    runs.functionNames.push_back(it->first);
                                    continue;
                                }
                            }

                            runs.other = true;
                        }

                        return runs;
                    }

                    // A call of a value's arguments: its operands but the last, the value called
                    void bindValueCall(const Node& n, Binding& b) const
                    {
                        bindCall(n, b);

                        if (not b.params.empty())
                        {
                            b.params.pop_back();
                            b.values.pop_back();
                        }
                    }

                    // What a native gives a function it calls, by its parameter (NativeFacts::callArgumentsOf)
                    void bindNativeCall(const Node& n, const std::vector<std::pair<size_t, Given>>& with, Binding& b)
                    {
                        for (const auto& [from, given] : with)
                        {
                            LocSet at;

                            if (given & GivenValue)
                                at = argument(n, from);

                            // Entries, keys or either: where the specs give either (sort of a list gives entries,
                            // of a table keys), an object made here says which it is. A key is a string or an int
                            for (auto l : argument(n, from))
                            {
                                if (isValueOnly(l))
                                    continue;

                                const SiteKind kind = locs.depth(l) == 0 and locs.rootKind(l) == RootKind::Site ? locs.siteKind(l) : SiteKind::Native;
                                const bool list = kind == SiteKind::List;
                                const bool table = kind == SiteKind::Table or kind == SiteKind::Instance;

                                if ((given & GivenEntry) and not ((given & GivenKey) and table))
                                    at.push_back(childOf(l, Locations::AnyKey));

                                if ((given & GivenKey) and not ((given & GivenEntry) and list))
                                    at.push_back(locs.plainValue());
                            }

                            normalize(at);

                            b.owned.push_back(std::move(at));
                            b.params.push_back(&b.owned.back());
                            b.values.push_back(NoValue);
                        }
                    }

                    // A closure's parameters at a call, bound to its own: none for one not given, then its captures
                    void bindClosure(const MadeClosure& c, Binding& b) const
                    {
                        b.params.resize(c.arity, &noneSet);
                        b.values.resize(c.arity, NoValue);

                        for (const auto& capture : c.captures)
                        {
                            b.params.push_back(capture.outer == NoValue ? &unknownSet : &pts[capture.outer]);
                            b.values.push_back(capture.outer);
                        }
                    }

                    // A call's operands, its callee's parameters in order
                    void bindCall(const Node& call, Binding& b) const
                    {
                        b.params.reserve(call.in.size());

                        for (auto in : call.in)
                        {
                            b.params.push_back(&pts[in]);
                            b.values.push_back(in);
                        }
                    }

                    // What a callee's parameter key names at a call: the string constants the argument may
                    // be, a parameter of this body, else any key
                    std::vector<KeyId> keysAt(KeyId k, const Binding& b)
                    {
                        if (not locs.isParamKey(k))
                            return {k};

                        const uint32_t p = locs.paramOfKey(k);

                        if (p >= b.values.size() or b.values[p] == NoValue)
                            return {Locations::AnyKey};

                        std::vector<KeyId> out;

                        for (auto leaf : body.leaves(b.values[p]))
                        {
                            const Node& n = body.nodes[leaf];

                            if (const auto text = stringConstKey(n))
                                out.push_back(locs.key(*text));
                            else if (n.op == Op::Param)
                                out.push_back(locs.paramKey(n.param));
                            else
                                return {Locations::AnyKey};
                        }

                        if (out.empty())
                            return {Locations::AnyKey};

                        sortUnique(out);
                        return out;
                    }

                    // A location of a callee's summary, seen from a call: its parameter root becomes each
                    // location of the argument, its parameter keys the keys the arguments name
                    LocSet substitute(LocId l, const Binding& b)
                    {
                        std::vector<KeyId> path;
                        LocId root = l;

                        while (locs.depth(root) > 0)
                        {
                            path.push_back(locs.keyOf(root));
                            root = locs.parent(root);
                        }

                        std::reverse(path.begin(), path.end());

                        LocSet at;

                        switch (locs.rootKind(root))
                        {
                            case RootKind::Unknown: return {locs.unknown()};
                            case RootKind::Param:
                            {
                                const uint32_t p = locs.keyOf(root);
                                at = p < b.params.size() ? *b.params[p] : LocSet{};
                                break;
                            }

                            default: at = {root}; break;
                        }

                        for (auto k : path)
                        {
                            const auto keys = keysAt(k, b);
                            LocSet next;

                            for (auto base : at)
                            {
                                if (isValueOnly(base))
                                    continue;

                                for (auto key : keys)
                                    next.push_back(childOf(base, key));
                            }

                            normalize(next);
                            at = std::move(next);
                        }

                        normalize(at);
                        return at;
                    }

                    // What a call not followed may return: anything when it runs code of the program, else
                    // all it is handed, all reachable from it, and a value of the engine's own: an input
                    // made at that call, of which nothing is known
                    LocSet unknownResult(const Node& n)
                    {
                        if (runsProgramCode(n))
                            return {locs.unknown()};

                        LocSet out{locs.input(locs.text(siteOf(n)))};

                        for (auto l : handedLocs(n))
                        {
                            out.push_back(l);

                            if (not isValueOnly(l))
                                out.push_back(childOf(l, Locations::AnyKey));
                        }

                        return out;
                    }

                    LocSet value(ValueId v)
                    {
                        const Node& n = body.nodes[v];
                        LocSet out;

                        switch (n.op)
                        {
                            case Op::Const: out.push_back(n.name == "none" ? locs.noneValue() : locs.plainValue()); break;
                            case Op::Pure: out.push_back(locs.plainValue()); break;

                            case Op::Param: out.push_back(locs.param(n.param)); break;
                            case Op::Global: out.push_back(locs.global(n.name)); break;
                            case Op::Literal: out.push_back(n.site); break;
                            case Op::Unknown: out.push_back(locs.unknown()); break;

                            // The field may be unset, the key absent: none
                            case Op::Field:
                            {
                                for (auto l : argument(n, 0))
                                {
                                    if (not isValueOnly(l))
                                        out.push_back(childOf(l, n.key));
                                }

                                out.push_back(locs.noneValue());
                                break;
                            }

                            case Op::Phi: out = operandLocs(n); break;

                            case Op::Call:
                            {
                                const Summary* callee = calleeOf(n);

                                if (callee and not callee->wide)
                                {
                                    Binding b;
                                    bindCall(n, b);

                                    for (auto r : callee->returns)
                                    {
                                        const auto at = substitute(r, b);
                                        out.insert(out.end(), at.begin(), at.end());
                                    }
                                }
                                else if (not callee and n.callee != NoValue)
                                {
                                    // Not known yet: a later round of the points-to sets sees what it is
                                    if (pts[n.callee].empty())
                                        break;

                                    const Runs runs = runsOf(pts[n.callee], false);

                                    for (const auto& [closure, summary] : runs.closures)
                                    {
                                        Binding b;
                                        bindValueCall(n, b);
                                        bindClosure(*closure, b);

                                        for (auto r : summary->returns)
                                        {
                                            const auto at = substitute(r, b);
                                            out.insert(out.end(), at.begin(), at.end());
                                        }
                                    }

                                    if (runs.other)
                                    {
                                        const LocSet unknown = unknownResult(n);
                                        out.insert(out.end(), unknown.begin(), unknown.end());
                                    }
                                }
                                else
                                    out = unknownResult(n);

                                break;
                            }

                            case Op::Native:
                            {
                                switch (factsOf(natives.kindOf(n.name)).returns)
                                {
                                    case Returns::Fresh:
                                        out.push_back(natives.makesTable(n.name) ? siteOf(n) : locs.plainValue());
                                        break;

                                    // The builder makes a phi of it: never a node. The field may be absent
                                    case Returns::FieldOrDefault:
                                        out.push_back(locs.noneValue());
                                        break;

                                    // The list may hold nothing: none
                                    case Returns::EntryOfFirst:
                                    {
                                        for (auto l : argument(n, 0))
                                        {
                                            if (not isValueOnly(l))
                                                out.push_back(childOf(l, Locations::AnyKey));
                                        }

                                        out.push_back(locs.noneValue());
                                        break;
                                    }

                                    case Returns::NewHolding:
                                        out.push_back(siteOf(n));
                                        break;

                                    case Returns::First:
                                        out = argument(n, 0);
                                        break;

                                    case Returns::Unknown:
                                        out = unknownResult(n);
                                        break;
                                }

                                break;
                            }
                        }

                        return out;
                    }

                    // What each counted loop of the body writes while it runs (Summary::countedLoopWrites): the writes
                    // of its nodes and of its stores, and what the body writes as a whole, which may be anywhere
                    std::vector<LocSet> countedLoopWrites() const
                    {
                        std::vector<LocSet> out(body.countedLoops.size());

                        for (size_t k = 0; k < body.countedLoops.size(); ++k)
                        {
                            const CountedLoop& loop = body.countedLoops[k];

                            for (const auto& p : pending)
                            {
                                const bool inLoop = p.from == Pending::From::Store ? p.store >= loop.firstStore and p.store < loop.endStore :
                                                    p.node == NoValue or (p.node >= loop.firstNode and p.node < loop.endNode);

                                if (inLoop)
                                    out[k].push_back(p.at);
                            }

                            sortUnique(out[k]);
                        }

                        return out;
                    }

                    // What each call of the body writes (Summary::callWrites): the writes its node made
                    std::map<ValueId, LocSet> callWrites() const
                    {
                        std::map<ValueId, LocSet> out;

                        for (const auto& p : pending)
                        {
                            if (p.node != NoValue and (body.nodes[p.node].op == Op::Call or body.nodes[p.node].op == Op::Native))
                                out[p.node].push_back(p.at);
                        }

                        for (auto& [node, at] : out)
                            sortUnique(at);

                        return out;
                    }

                    // A write whose idempotence is never decided: the world it writes into is not known
                    void writeNeverIdempotent(LocId at)
                    {
                        pending.push_back(Pending{at, Pending::From::NeverIdempotent, 0, 0, {}});
                    }

                    // A write of store `i` of the body
                    void writeFromStore(LocId at, size_t i)
                    {
                        pending.push_back(Pending{at, Pending::From::Store, i, 0, {}});
                    }

                    // A write made by the call node `call`, whose callee's idempotence is `idempotence`
                    void writeFromCall(LocId at, ValueId call, const Idempotence& idempotence)
                    {
                        pending.push_back(Pending{at, Pending::From::Call, 0, call, idempotence});
                    }

                    // Records that the object `value` is stored at `at`. An object stored in its own location is
                    // recorded too: a path may name several objects (entries, or a slot rewritten), and one of
                    // them may have moved to another. A value only goes with the others of its kind
                    void edge(LocId at, LocId value)
                    {
                        (isValueOnly(value) ? valueEdges : edges).push_back(Edge{at, value});
                    }

                    // A call not followed: it may write all it is handed, and store any of it in any other;
                    // when it runs code of the program, it may write anything
                    void unknownCall(const Node& n)
                    {
                        unknown = true;

                        if (runsProgramCode(n))
                            writeNeverIdempotent(locs.unknown());

                        const LocSet all = handedLocs(n);

                        for (auto a : all)
                        {
                            if (isValueOnly(a))
                                continue;

                            // What it is handed it may keep, where other code not followed finds it
                            escape(a);

                            const LocId inside = childOf(a, Locations::AnyKey);
                            writeNeverIdempotent(inside);

                            for (auto b : all)
                            {
                                edge(inside, b);

                                if (not isValueOnly(b))
                                    edge(inside, childOf(b, Locations::AnyKey));
                            }
                        }
                    }

                    void applyCallee(ValueId v, const Summary& callee)
                    {
                        const Node& n = body.nodes[v];

                        reads.insert(n.name);

                        // Too big to follow: what it does to the world, as a call not followed
                        if (callee.wide)
                        {
                            reads.insert(callee.reads.begin(), callee.reads.end());
                            rebinds.insert(callee.rebinds.begin(), callee.rebinds.end());
                            unknown = unknown or callee.unknown;
                            unknownCall(n);
                            return;
                        }

                        Binding b;
                        bindCall(n, b);
                        applySummary(v, callee, b, true);
                    }

                    // What a callee does, seen from the call `v` that binds its parameters so. `byOperands`: its
                    // parameters are the call's operands in order, a write's idempotence is decided by them;
                    // else no write is idempotent
                    void applySummary(ValueId v, const Summary& callee, const Binding& b, bool byOperands)
                    {
                        reads.insert(callee.reads.begin(), callee.reads.end());
                        rebinds.insert(callee.rebinds.begin(), callee.rebinds.end());
                        unknown = unknown or callee.unknown;
                        reachesAnything = reachesAnything or callee.reachesAnything;

                        for (auto e : callee.escapes)
                        {
                            for (auto at : substitute(e, b))
                                escape(at);
                        }

                        for (const auto& w : callee.writes)
                        {
                            for (auto at : substitute(w.at, b))
                            {
                                if (byOperands)
                                    writeFromCall(at, v, w.idempotence);
                                else
                                    writeNeverIdempotent(at);
                            }
                        }

                        for (const auto* calleeEdges : {&callee.edges, &callee.valueEdges})
                        {
                            for (const auto& e : *calleeEdges)
                            {
                                const LocSet values = substitute(e.value, b);

                                for (auto at : substitute(e.at, b))
                                {
                                    for (auto value : values)
                                        edge(at, value);
                                }
                            }
                        }
                    }

                    // A closure of the body run as code not followed (its summary too big, or not made): what it
                    // writes through its captures is `?`, they escape
                    void escapeCaptures(const Runs& runs)
                    {
                        for (const MadeClosure* c : runs.notFollowed)
                        {
                            for (const auto& capture : c->captures)
                            {
                                if (capture.outer == NoValue)
                                    reachesAnything = true;
                                else
                                {
                                    for (auto l : pts[capture.outer])
                                        escape(l);
                                }
                            }
                        }
                    }

                    // A call of a value: each closure of this body it may be runs; anything else, as a call
                    // not followed
                    void callValue(ValueId v)
                    {
                        const Node& n = body.nodes[v];
                        const Runs runs = runsOf(pts[n.callee], false);

                        for (const auto& [closure, summary] : runs.closures)
                        {
                            Binding b;
                            bindValueCall(n, b);
                            bindClosure(*closure, b);
                            applySummary(v, *summary, b, false);
                        }

                        if (runs.other)
                            unknownCall(n);

                        escapeCaptures(runs);
                    }

                    // A native that calls arguments: its own effects on what it is handed, then each function it
                    // calls run with what the native gives it. One not followed may do anything
                    void callNative(ValueId v)
                    {
                        const Node& n = body.nodes[v];
                        unknownCall(n);

                        const auto& called = calledArguments.at(v);

                        for (size_t i = 0; i < n.in.size() and i < called.size(); ++i)
                        {
                            if (called[i].empty())
                                continue;

                            const Runs runs = runsOf(pts[n.in[i]], true);

                            for (const auto& [closure, summary] : runs.closures)
                            {
                                Binding b;
                                bindNativeCall(n, called[i], b);
                                bindClosure(*closure, b);
                                applySummary(v, *summary, b, false);
                            }

                            for (size_t f = 0; f < runs.functions.size(); ++f)
                            {
                                Binding b;
                                bindNativeCall(n, called[i], b);
                                reads.insert(runs.functionNames[f]);
                                applySummary(v, *runs.functions[f], b, false);
                            }

                            if (runs.other)
                            {
                                unknown = true;
                                writeNeverIdempotent(locs.unknown());
                            }

                            escapeCaptures(runs);
                        }
                    }

                    // A closure of the body that may run where it is not followed: handed to code not followed (a
                    // call but as the value called, a native but as an argument it only calls), stored, returned,
                    // given to a global or captured. That code may call it at any time, with anything
                    bool closureEscapes() const
                    {
                        if (body.closures.empty())
                            return false;

                        // A set that hit its guard is the unknown: it no longer shows the closures in it
                        if (not collapsedValues.empty())
                            return true;

                        LocSet sites;

                        for (const auto& c : body.closures)
                            sites.push_back(c.site);

                        sortUnique(sites);

                        auto holds = [&](ValueId v) {
                            return std::any_of(pts[v].begin(), pts[v].end(), [&](LocId l) { return std::binary_search(sites.begin(), sites.end(), l); });
                        };

                        for (ValueId v = 0; v < body.nodes.size(); ++v)
                        {
                            const Node& n = body.nodes[v];

                            if (n.op != Op::Call and n.op != Op::Native)
                                continue;

                            auto called = calledArguments.find(v);

                            for (size_t i = 0; i < n.in.size(); ++i)
                            {
                                const bool calledOnly = (n.op == Op::Call and n.callee != NoValue and i + 1 == n.in.size()) or
                                                        (called != calledArguments.end() and i < called->second.size() and not called->second[i].empty());

                                if (not calledOnly and holds(n.in[i]))
                                    return true;
                            }
                        }

                        for (const auto& s : body.stores)
                        {
                            if (holds(s.value))
                                return true;
                        }

                        for (auto r : body.returns)
                        {
                            if (holds(r))
                                return true;
                        }

                        for (const auto* given : {&body.rebinds, &body.defines})
                        {
                            for (const auto& [name, value] : *given)
                            {
                                if (holds(value))
                                    return true;
                            }
                        }

                        for (const auto& c : body.closures)
                        {
                            for (const auto& capture : c.captures)
                            {
                                if (capture.outer != NoValue and holds(capture.outer))
                                    return true;
                            }
                        }

                        return false;
                    }

                    // The closures of the body may run where they are not followed: what they capture escapes, and
                    // what each would hand code not followed when it runs (its own parameters are what that code
                    // gives it, which escaped already)
                    void escapeClosures()
                    {
                        for (const auto& c : body.closures)
                        {
                            for (const auto& capture : c.captures)
                            {
                                if (capture.outer != NoValue)
                                {
                                    for (auto l : pts[capture.outer])
                                        escape(l);
                                }
                            }

                            auto summary = summaries.find(c.name);

                            if (summary == summaries.end())
                            {
                                reachesAnything = true;
                                continue;
                            }

                            reachesAnything = reachesAnything or summary->second.reachesAnything;

                            Binding b;
                            bindClosure(c, b);

                            for (auto e : summary->second.escapes)
                            {
                                for (auto at : substitute(e, b))
                                    escape(at);
                            }
                        }
                    }

                    // What the body does to the world, once the points-to sets are known
                    void effects()
                    {
                        for (ValueId v = 0; v < body.nodes.size(); ++v)
                        {
                            const Node& n = body.nodes[v];
                            const size_t before = pending.size();

                            if (n.op == Op::Global)
                                reads.insert(n.name);
                            else if (n.op == Op::Call)
                            {
                                if (const Summary* callee = calleeOf(n))
                                    applyCallee(v, *callee);
                                else if (n.callee != NoValue)
                                    callValue(v);
                                else if (calledArguments.count(v))
                                    callNative(v);
                                else
                                    unknownCall(n);
                            }
                            else if (n.op == Op::Native)
                            {
                                const NativeKindFacts facts = factsOf(natives.kindOf(n.name));

                                if (facts.returns == Returns::Unknown)
                                    unknownCall(n);

                                // Its store of what it puts in is in the body's stores
                                if (facts.writesFirst)
                                {
                                    for (auto l : argument(n, 0))
                                    {
                                        if (not isValueOnly(l))
                                            writeNeverIdempotent(childOf(l, Locations::AnyKey));
                                    }
                                }

                                if (facts.copiesFirst)
                                {
                                    const LocId inside = childOf(siteOf(n), Locations::AnyKey);

                                    for (auto l : argument(n, 0))
                                    {
                                        if (not isValueOnly(l))
                                            edge(inside, childOf(l, Locations::AnyKey));
                                    }
                                }
                            }

                            // The writes this node makes: a counted loop it is in makes them
                            for (size_t i = before; i < pending.size(); ++i)
                                pending[i].node = v;
                        }

                        // A value only has no field: a store into one writes nothing
                        for (size_t i = 0; i < body.stores.size(); ++i)
                        {
                            for (auto l : pts[body.stores[i].base])
                            {
                                if (not isValueOnly(l))
                                    writeFromStore(childOf(l, body.stores[i].key), i);
                            }
                        }

                        const bool closuresEscape = closureEscapes();

                        if (body.unknown or closuresEscape)
                        {
                            unknown = true;
                            writeNeverIdempotent(locs.unknown());
                        }

                        reachesAnything = reachesAnything or body.unknownAnything;

                        // A capture whose value is not known is bound to `?` where the closure is called: it may be
                        // a table no code not followed reaches
                        for (const auto& c : body.closures)
                        {
                            for (const auto& capture : c.captures)
                                reachesAnything = reachesAnything or capture.outer == NoValue;
                        }

                        for (auto v : body.handed)
                        {
                            for (auto l : pts[v])
                                escape(l);
                        }

                        if (closuresEscape)
                            escapeClosures();

                        // Every write of the body is known: what depends on them may be decided
                        for (const auto& p : pending)
                            written.push_back(p.at);

                        sortUnique(written);

                        storeEdges();
                        globalEdges();
                    }

                    // What each store of the body puts where, once `written` is whole. The field's own old
                    // value written back makes no new alias
                    void storeEdges()
                    {
                        for (const auto& s : body.stores)
                        {
                            LocSet stored;

                            for (auto leaf : newLeaves(s))
                                stored.insert(stored.end(), pts[leaf].begin(), pts[leaf].end());

                            sortUnique(stored);

                            for (auto l : pts[s.base])
                            {
                                if (isValueOnly(l))
                                    continue;

                                const LocId at = childOf(l, s.key);

                                for (auto value : stored)
                                    edge(at, value);
                            }
                        }

                        // A literal's constant entries: values only, held from its making
                        for (const auto& s : body.entries)
                        {
                            for (auto l : pts[s.base])
                            {
                                if (isValueOnly(l))
                                    continue;

                                for (auto value : pts[s.value])
                                    edge(childOf(l, s.key), value);
                            }
                        }
                    }

                    // What the globals the body assigns or defines are given; it also notes the globals it assigns
                    void globalEdges()
                    {
                        for (const auto& [name, value] : body.rebinds)
                        {
                            rebinds.insert(name);

                            for (auto l : pts[value])
                                edge(locs.global(name), l);
                        }

                        for (const auto& [name, value] : body.defines)
                        {
                            for (auto l : pts[value])
                                edge(locs.global(name), l);
                        }
                    }

                    // The value a field node is read with, when it is read by `t[i]`: `i`'s value
                    bool indexOf(ValueId f, ValueId& index) const
                    {
                        const Node& n = body.nodes[f];

                        if (not n.origin)
                            return false;

                        // Only an expression whose value is this very node is looked into
                        const auto* e = static_cast<const Expression*>(n.origin);
                        auto it = body.valueOf.find(e);

                        if (it == body.valueOf.end() or it->second != f or e->kind() != AstKind::IndexGet)
                            return false;

                        const auto* get = static_cast<const IndexGet*>(e);
                        auto at = body.valueOf.find(get->index.get());

                        if (at == body.valueOf.end())
                            return false;

                        index = at->second;
                        return true;
                    }

                    // A write of the slot a field reads, or above it: the field may read another object after it.
                    // A write below the slot leaves the object in place
                    bool slotRewritten(ValueId field) const
                    {
                        for (auto l : pts[field])
                        {
                            for (auto w : written)
                            {
                                if (locs.depth(w) <= locs.depth(l) and locs.overlaps(w, l))
                                    return true;
                            }
                        }

                        return false;
                    }

                    // Two values that are the one object: the same value, or the same field of the one object,
                    // a slot this body does not rewrite (a field of a key not known only when both are read with
                    // the same index value)
                    bool sameObject(ValueId a, ValueId b) const
                    {
                        if (a == b)
                            return true;

                        const Node& na = body.nodes[a];
                        const Node& nb = body.nodes[b];

                        if (na.op != Op::Field or nb.op != Op::Field or na.key != nb.key or na.in.empty() or nb.in.empty())
                            return false;

                        if (na.key == Locations::AnyKey)
                        {
                            ValueId ia, ib;

                            if (not indexOf(a, ia) or not indexOf(b, ib) or ia != ib)
                                return false;
                        }

                        return not slotRewritten(a) and not slotRewritten(b) and sameObject(na.in[0], nb.in[0]);
                    }

                    // A store's value that is the field it writes, read before: `t.f = lookup(t, "f", 1)`. A store
                    // of a key not known writes some entry: nothing shows it is the entry read
                    bool ownOldValue(ValueId leaf, const Store& s) const
                    {
                        const Node& n = body.nodes[leaf];
                        return s.key != Locations::AnyKey and n.op == Op::Field and n.key == s.key and not n.in.empty() and
                               sameObject(n.in[0], s.base);
                    }

                    // A loop's header phi fed by a value made inside the loop, which comes after the phi. One fed
                    // only by what was made before it is not seen: a for-in's entry, made once before the phis and
                    // standing for every turn. That entry's key is `*`, so ownOldValue refuses it by its key
                    bool loopPhi(ValueId v) const
                    {
                        const Node& n = body.nodes[v];
                        return n.op == Op::Phi and std::any_of(n.in.begin(), n.in.end(), [v](ValueId in) { return in > v; });
                    }

                    // The leaves of a value that may come from an earlier turn of a loop: all behind a header phi.
                    // One SSA id stands for every turn, so such a leaf is not what the field holds now
                    std::set<ValueId> carriedLeaves(ValueId v) const
                    {
                        std::set<ValueId> out;
                        std::vector<bool> seen(body.nodes.size(), false);
                        std::vector<ValueId> todo{v};

                        while (not todo.empty())
                        {
                            const ValueId at = todo.back();
                            todo.pop_back();

                            if (seen[at] or body.nodes[at].op != Op::Phi)
                                continue;

                            seen[at] = true;

                            if (loopPhi(at))
                            {
                                const auto behind = body.leaves(at);
                                out.insert(behind.begin(), behind.end());
                            }
                            else
                                todo.insert(todo.end(), body.nodes[at].in.begin(), body.nodes[at].in.end());
                        }

                        return out;
                    }

                    // The leaves of a store's value, without the field's own old value
                    std::vector<ValueId> newLeaves(const Store& s) const
                    {
                        const auto carried = carriedLeaves(s.value);
                        std::vector<ValueId> out;

                        for (auto leaf : body.leaves(s.value))
                        {
                            if (carried.count(leaf) or not ownOldValue(leaf, s))
                                out.push_back(leaf);
                        }

                        return out;
                    }

                    // A slot whose write may be idempotent: not the unknown, not deep, not of a key not known
                    bool mayBeIdempotent(LocId at) const
                    {
                        return not isUnknown(at) and locs.depth(at) > 0 and not locs.deep(at) and locs.keyOf(at) != Locations::AnyKey;
                    }

                    bool writtenHere(const LocSet& at) const
                    {
                        for (auto l : at)
                        {
                            for (auto w : written)
                            {
                                if (locs.overlaps(l, w))
                                    return true;
                            }
                        }

                        return false;
                    }

                    // Made only of what is the same on every run (the arguments and globals it needs noted);
                    // `state`: 1 while looked at (a cycle is not shown invariant), 2 invariant, 3 not
                    bool invariantMade(ValueId v, Idempotence& out, std::map<ValueId, int>& state) const
                    {
                        for (auto leaf : body.leaves(v))
                        {
                            if (not invariantLeaf(leaf, out, state))
                                return false;
                        }

                        return true;
                    }

                    void noteNeed(const Node& n, Idempotence& out) const
                    {
                        if (n.op == Op::Param)
                            out.needsParams.insert(n.param);
                        else
                            out.needsGlobals.insert(n.name);
                    }

                    // The base of a field read: only its reference must be the same on every run, the field
                    // read itself is what must not be written
                    bool invariantBase(ValueId base, Idempotence& out, std::map<ValueId, int>& state) const
                    {
                        for (auto leaf : body.leaves(base))
                        {
                            const Node& n = body.nodes[leaf];

                            if (n.op == Op::Param or n.op == Op::Global)
                                noteNeed(n, out);
                            else if (not invariantLeaf(leaf, out, state))
                                return false;
                        }

                        return true;
                    }

                    bool invariantLeaf(ValueId v, Idempotence& out, std::map<ValueId, int>& state) const
                    {
                        auto it = state.find(v);

                        if (it != state.end())
                            return it->second == 2;

                        state[v] = 1;

                        const Node& n = body.nodes[v];
                        bool fine = false;

                        switch (n.op)
                        {
                            case Op::Const: fine = true; break;

                            // What this body writes is not the same on every run, even handed in
                            case Op::Param:
                            case Op::Global:
                                noteNeed(n, out);
                                fine = not writtenHere(pts[v]);
                                break;

                            // A native making a table makes a new one each run, as a literal does
                            case Op::Native:
                            case Op::Pure:
                            {
                                fine = n.op == Op::Pure or (natives.kindOf(n.name) == NativeKind::Fresh and not natives.makesTable(n.name));

                                for (auto in : n.in)
                                    fine = fine and invariantMade(in, out, state);

                                break;
                            }

                            case Op::Field:
                                fine = not n.in.empty() and invariantBase(n.in[0], out, state) and not writtenHere(pts[v]);
                                break;

                            default:
                                break;
                        }

                        state[v] = fine ? 2 : 3;
                        return fine;
                    }

                    Idempotence decide(const Pending& p) const
                    {
                        Idempotence out;

                        if (p.from == Pending::From::NeverIdempotent or not mayBeIdempotent(p.at))
                            return out;

                        std::map<ValueId, int> state;

                        if (p.from == Pending::From::Store)
                        {
                            const Store& s = body.stores[p.store];
                            out.shape = true;

                            for (auto leaf : newLeaves(s))
                            {
                                if (not invariantLeaf(leaf, out, state))
                                {
                                    out.shape = false;
                                    break;
                                }
                            }

                            return out;
                        }

                        // A callee's write: the arguments it needs must be invariant-made here
                        const Node& call = body.nodes[p.call];
                        out.shape = p.callee.shape;
                        out.needsGlobals = p.callee.needsGlobals;

                        for (const auto& name : p.callee.needsGlobals)
                            out.shape = out.shape and not writtenHere({locs.global(name)});

                        for (auto param : p.callee.needsParams)
                        {
                            if (not out.shape)
                                break;

                            if (param < call.in.size() and not invariantMade(call.in[param], out, state))
                                out.shape = false;
                        }

                        return out;
                    }

                    void decideWrites(Summary& out) const
                    {
                        std::map<LocId, Idempotence> writes;

                        for (const auto& p : pending)
                        {
                            const Idempotence decided = decide(p);
                            auto it = writes.find(p.at);

                            if (it == writes.end())
                                writes.emplace(p.at, decided);
                            else
                                join(it->second, decided);
                        }

                        for (auto& [at, idempotence] : writes)
                            out.writes.push_back(Write{at, std::move(idempotence)});
                    }
                };

                std::string idempotenceText(const Idempotence& i)
                {
                    std::string out = i.shape ? "=" : "!";

                    for (auto p : i.needsParams)
                        out += " #" + std::to_string(p);

                    for (const auto& g : i.needsGlobals)
                        out += " g:" + g;

                    return out;
                }

                std::string listed(std::vector<std::string> texts)
                {
                    std::sort(texts.begin(), texts.end());
                    std::string out;

                    for (const auto& t : texts)
                        out += (out.empty() ? "" : ",") + t;

                    return out;
                }
            }

            std::string Summary::digest(const Locations& locs) const
            {
                std::vector<std::string> returned, written, stored, held;

                for (auto r : returns)
                    returned.push_back(locs.text(r));

                for (const auto& w : writes)
                    written.push_back(locs.text(w.at) + idempotenceText(w.idempotence));

                for (const auto& e : edges)
                    stored.push_back(locs.text(e.at) + "<-" + locs.text(e.value));

                for (const auto& e : valueEdges)
                    held.push_back(locs.text(e.at) + "<-" + locs.text(e.value));

                std::ostringstream out;
                out << "arity " << arity << "; returns " << listed(returned) << "; writes " << listed(written) << "; edges " << listed(stored)
                    << "; values " << listed(held) << "; reads " << listed({reads.begin(), reads.end()}) << "; rebinds " << listed({rebinds.begin(), rebinds.end()})
                    << (unknown ? "; unknown" : "") << (wide ? "; wide" : "");

                if (not escapes.empty())
                {
                    std::vector<std::string> escaped;

                    for (auto l : escapes)
                        escaped.push_back(locs.text(l));

                    out << "; escapes " << listed(escaped);
                }

                if (reachesAnything)
                    out << "; reaches anything";

                return out.str();
            }

            Evaluator::Evaluator(Locations& locs, const std::map<std::string, Summary>& summaries,
                                 std::function<bool(const std::string&)> followed, std::function<bool(const std::string&)> defined,
                                 const NativeFacts& natives) :
                locs(locs), summaries(summaries), followed(std::move(followed)), defined(std::move(defined)), natives(natives)
            {
            }

            Summary Evaluator::evaluate(const BodyIR& body)
            {
                return BodyEvaluation(locs, summaries, followed, defined, natives, body).evaluate(collapsedCount);
            }

            size_t Evaluator::collapsed() const
            {
                return collapsedCount;
            }

            namespace
            {
                // The functions followed and who calls whom among them, each by its index in `names`
                struct CallGraph
                {
                    std::vector<std::string> names;
                    std::vector<std::vector<uint32_t>> calls;  // By caller: its callees, sorted
                    std::vector<bool> selfCall;                // By function: it calls itself
                };

                CallGraph followedCallGraph(const std::map<std::string, BodyIR>& bodies, const std::function<bool(const std::string&)>& followed,
                                            const NativeFacts& natives)
                {
                    CallGraph graph;
                    std::map<std::string, uint32_t> indexOf;

                    for (const auto& [name, body] : bodies)
                    {
                        if (followed(name))
                        {
                            indexOf[name] = static_cast<uint32_t>(graph.names.size());
                            graph.names.push_back(name);
                        }
                    }

                    graph.calls.resize(graph.names.size());
                    graph.selfCall.assign(graph.names.size(), false);

                    for (uint32_t f = 0; f < graph.names.size(); ++f)
                    {
                        std::set<uint32_t> callees;

                        const BodyIR& body = bodies.at(graph.names[f]);

                        for (const auto& n : body.nodes)
                        {
                            if (n.op != Op::Call or n.name.empty())
                                continue;

                            auto it = indexOf.find(n.name);

                            if (it != indexOf.end())
                            {
                                callees.insert(it->second);
                                continue;
                            }

                            // A function handed by its name to a native that calls it (sort's comparator)
                            for (size_t i = 0; i < n.in.size(); ++i)
                            {
                                if (natives.callArgumentsOf(n.name, i).empty())
                                    continue;

                                for (auto leaf : body.leaves(n.in[i]))
                                {
                                    const Node& handed = body.nodes[leaf];
                                    auto called = handed.op == Op::Global ? indexOf.find(handed.name) : indexOf.end();

                                    if (called != indexOf.end())
                                        callees.insert(called->second);
                                }
                            }
                        }

                        // A closure it makes is what it may call: summed up before it
                        for (const auto& c : body.closures)
                        {
                            auto it = indexOf.find(c.name);

                            if (it != indexOf.end())
                                callees.insert(it->second);
                        }

                        graph.selfCall[f] = callees.count(f) > 0;
                        graph.calls[f].assign(callees.begin(), callees.end());
                    }

                    return graph;
                }
            }

            std::map<std::string, Summary> summarize(const std::map<std::string, BodyIR>& bodies, Locations& locs,
                                                     const std::function<bool(const std::string&)>& followed,
                                                     const std::function<bool(const std::string&)>& defined, const NativeFacts& natives,
                                                     size_t& collapsed)
            {
                collapsed = 0;

                const CallGraph graph = followedCallGraph(bodies, followed, natives);
                const auto& names = graph.names;

                std::map<std::string, Summary> out;

                // Callees before their callers
                for (const auto& component : stronglyConnected(graph.calls))
                {
                    if (component.size() == 1 and not graph.selfCall[component[0]])
                    {
                        const std::string& name = names[component[0]];
                        Evaluator evaluator(locs, out, followed, defined, natives);
                        out[name] = evaluator.evaluate(bodies.at(name));
                        collapsed += evaluator.collapsed();
                        continue;
                    }

                    // A cycle: from nothing, each summary joined with its next evaluation until none changes.
                    // Summaries only grow over finitely many locations (bounded paths), so this ends.
                    std::map<std::string, std::string> digests;
                    std::map<std::string, size_t> lastCollapsed;

                    for (auto f : component)
                    {
                        Summary empty;
                        empty.arity = arityOf(bodies.at(names[f]));
                        digests[names[f]] = empty.digest(locs);
                        out[names[f]] = std::move(empty);
                    }

                    bool changed = true;

                    while (changed)
                    {
                        changed = false;

                        for (auto f : component)
                        {
                            const std::string& name = names[f];
                            Evaluator evaluator(locs, out, followed, defined, natives);
                            Summary next = joined(out[name], evaluator.evaluate(bodies.at(name)));
                            lastCollapsed[name] = evaluator.collapsed();
                            widenIfTooBig(next, locs);

                            std::string digest = next.digest(locs);

                            if (digest != digests[name])
                            {
                                changed = true;
                                digests[name] = std::move(digest);
                            }

                            out[name] = std::move(next);
                        }
                    }

                    for (const auto& [name, count] : lastCollapsed)
                        collapsed += count;
                }

                return out;
            }
        }
    }
}
