#include "stdafx.h"

#include "effects.h"

#include "ast_analysis.h"

#include "Compiler/ast/analysis/graph.h"
#include "Interpreter/typespec.h"
#include "logger.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <type_traits>
#include <utility>

namespace pg
{
    namespace ast
    {
        using namespace analysis;

        namespace
        {
            constexpr const char* DOM = "Effects";

            // Whether a class is defined anywhere but at the top level
            bool definesClassBelow(const StatementPtr& s)
            {
                if (s->kind() != AstKind::ClassStatement)
                    return holdsStatement(s, AstKind::ClassStatement, Reach::IntoFunctions);

                for (auto methods = std::static_pointer_cast<ClassStatement>(s)->methods; not methods.empty(); methods.pop())
                {
                    if (holdsStatement(methods.front()->body, AstKind::ClassStatement, Reach::IntoFunctions))
                        return true;
                }

                return false;
            }

            // The refusal for a field named like a method
            std::string fieldNamedLikeMethod(const std::string& name)
            {
                return "a class has a method of the name of a field: `" + name + "`";
            }

            // Why a program's classes are not all that runs behind what they show, "" when they are.
            // `functions`: what the program can call by name
            std::string whyNotFollowed(const std::vector<std::vector<StatementPtr>>& files, const ClassModel& model,
                                       const std::map<std::string, int>& functions)
            {
                std::string why;

                auto isMethod = [&](const std::string& name) { return model.methods.count(name) > 0; };

                std::unordered_set<const Expression*> called;

                const ExprVisit look = [&](const ExprPtr& e) {
                    const AstKind type = e->kind();

                    if (type == AstKind::CallExpression)
                        called.insert(std::static_pointer_cast<CallExpression>(e)->caller.get());
                    else if (type == AstKind::Set and isMethod(std::static_pointer_cast<Set>(e)->name.text))
                        why = fieldNamedLikeMethod(std::static_pointer_cast<Set>(e)->name.text);
                    else if (type == AstKind::Atom)
                    {
                        const auto& value = std::static_pointer_cast<Atom>(e)->value;

                        if (value.type == UnionType::STRING and isMethod(value.toString()))
                            why = fieldNamedLikeMethod(value.toString());
                    }
                    else if (type == AstKind::List)
                    {
                        auto entries = std::static_pointer_cast<List>(e)->entries;

                        for (; not entries.empty(); entries.pop())
                        {
                            const auto& entry = entries.front();

                            if (entry.explicitKey and entry.key and isMethod(entry.key->getName()))
                                why = fieldNamedLikeMethod(entry.key->getName());
                        }
                    }
                    else if (type == AstKind::Var and not called.count(e.get()))
                    {
                        const std::string& name = std::static_pointer_cast<Var>(e)->name.text;

                        // In a field, it is what a call of a method may run
                        if (functions.count(name) or model.classes.count(name))
                            why = "a class's program hands a function around: `" + name + "`";
                    }
                };

                for (const auto& file : files)
                {
                    for (const auto& s : file)
                    {
                        eachExpr(s, look, true);

                        if (not why.empty())
                            return why;
                    }
                }

                return "";
            }

            // What a statement declares at the top level, "" when nothing
            std::string declaredBy(const StatementPtr& s)
            {
                switch (s->kind())
                {
                    case AstKind::VariableStatement: return std::static_pointer_cast<VariableStatement>(s)->name.text;
                    case AstKind::FunctionStatement: return std::static_pointer_cast<FunctionStatement>(s)->name.text;
                    case AstKind::ClassStatement: return std::static_pointer_cast<ClassStatement>(s)->name.text;
                    default: return "";
                }
            }

            // The same statements by kind and name, at every index
            bool shapeIs(const std::vector<StatementPtr>& a, const std::vector<StatementPtr>& b)
            {
                return a.size() == b.size() and std::equal(a.begin(), a.end(), b.begin(), [](const StatementPtr& x, const StatementPtr& y)
                {
                    return x->kind() == y->kind() and declaredBy(x) == declaredBy(y);
                });
            }

            std::vector<std::string> textsOf(const Locations& locs, const std::vector<LocId>& at)
            {
                std::vector<std::string> out;

                for (auto l : at)
                    out.push_back(locs.text(l));

                std::sort(out.begin(), out.end());
                return out;
            }
        }

        ObjectSet::ObjectSet(std::vector<LocId> objects) : items(std::move(objects))
        {
            sortUnique(items);
        }

        size_t ObjectSet::count(LocId object) const
        {
            return std::binary_search(items.begin(), items.end(), object) ? 1 : 0;
        }

        bool ObjectSet::insert(LocId object)
        {
            auto at = std::lower_bound(items.begin(), items.end(), object);

            if (at != items.end() and *at == object)
                return false;

            items.insert(at, object);
            return true;
        }

        bool ObjectSet::insert(const ObjectSet& objects)
        {
            if (std::includes(items.begin(), items.end(), objects.items.begin(), objects.items.end()))
                return false;

            std::vector<LocId> both;
            both.reserve(items.size() + objects.items.size());
            std::set_union(items.begin(), items.end(), objects.items.begin(), objects.items.end(), std::back_inserter(both));
            items = std::move(both);
            return true;
        }

        Summary ProgramEffects::evaluate(const BodyIR& body)
        {
            auto isFollowed = [this](const std::string& name) { return bodies.followed.count(name) > 0; };
            auto isDefined = [this](const std::string& name) { return not isNotDefined(name); };

            Evaluator evaluator(locs, bodies.summaries, isFollowed, isDefined, natives);
            Summary out = evaluator.evaluate(body);
            decisions.collapsedValues += evaluator.collapsed();
            return out;
        }

        const BodyIR* ProgramEffects::bodyOf(const std::string& function) const
        {
            const auto it = bodies.followedBodies.find(function);

            if (it != bodies.followedBodies.end())
                return &it->second;

            const BodyIR* found = nullptr;

            for (const auto& [name, body] : bodies.otherBodies)
            {
                if (name != function)
                    continue;

                // Which of them a call runs is not known
                if (found)
                    return nullptr;

                found = &body;
            }

            return found;
        }

        const BodyIR* ProgramEffects::bodyOf(const StatementPtr& statement) const
        {
            const auto it = bodies.statementBodyAt.find(statement.get());

            return it == bodies.statementBodyAt.end() ? nullptr : &bodies.statementBodies[it->second].second;
        }

        const Summary& ProgramEffects::summaryOfStatement(const StatementPtr& statement) const
        {
            static const Summary nothing;

            if (not statement)
                return nothing;

            auto known = bodies.topLevel.find(statement.get());

            if (known != bodies.topLevel.end())
                return known->second;

            // Not one of the program's: it may do anything
            if (not caches.anything.unknown)
            {
                caches.anything.unknown = true;
                caches.anything.writes.push_back(Write{locs.unknown(), {}});
            }

            return caches.anything;
        }

        StatementEffects ProgramEffects::effectsFrom(const Summary& summary) const
        {
            StatementEffects effects;
            effects.reads = summary.reads;
            effects.rebinds = summary.rebinds;
            effects.unknown = summary.unknown;

            for (const auto& w : summary.writes)
                effects.writes.push_back(w.at);

            return effects;
        }

        bool ProgramEffects::isInput(LocId l) const
        {
            const LocId root = locs.rootOf(l);
            return locs.rootKind(root) == RootKind::Input or (locs.rootKind(root) == RootKind::Global and defs.definedRoots.count(root) == 0);
        }

        bool ProgramEffects::madeOutside(LocId object) const
        {
            if (locs.rootKind(object) == RootKind::Unknown or isInput(object))
                return true;

            if (locs.rootKind(object) == RootKind::Site and locs.depth(object) == 0)
                return locs.siteKind(object) == SiteKind::Native;

            // The sites that go by its name; a global's own value has none
            auto named = heap.sitesNamed.find(object);

            return named == heap.sitesNamed.end() or named->second.empty() or
                   std::any_of(named->second.begin(), named->second.end(), [this](LocId site) { return locs.siteKind(site) == SiteKind::Native; });
        }

        bool ProgramEffects::heldBelow(const std::string& className, LocId l) const
        {
            // The path from `this` down to l, its keys in order
            std::vector<KeyId> keys;

            for (LocId at = l; locs.depth(at) > 0; at = locs.parent(at))
                keys.push_back(locs.isParamKey(locs.keyOf(at)) ? Locations::AnyKey : locs.keyOf(at));

            std::reverse(keys.begin(), keys.end());

            // Every object the heap holds fields of that may be an instance of the class
            std::set<LocId> objects;

            for (const auto& [o, fields] : heap.fields)
            {
                std::set<std::string> classes;

                if (not classesOfObject(o, classes) or classes.count(className) or classes.count("*"))
                    objects.insert(o);
            }

            for (const KeyId key : keys)
            {
                std::set<LocId> next;

                for (auto o : objects)
                {
                    if (madeOutside(o))
                        return true;

                    auto fields = heap.fields.find(o);

                    if (fields == heap.fields.end())
                        continue;

                    for (const auto& [k, held] : fields->second)
                    {
                        if (key == Locations::AnyKey or k == key or k == Locations::AnyKey)
                            next.insert(held.begin(), held.end());
                    }
                }

                objects = std::move(next);
            }

            // Nothing seen there is not known either
            return objects.empty() or std::any_of(objects.begin(), objects.end(), [this](LocId o) { return madeOutside(o); });
        }

        bool ProgramEffects::writesIntoOutside() const
        {
            auto intoOutside = [this](const BodyIR& body)
            {
                const Summary* summary = summaryOfBody(body);

                if (not summary)
                    return false;

                for (const auto& store : body.stores)
                {
                    if (store.base >= summary->valueLocs.size())
                        return true;

                    for (auto l : summary->valueLocs[store.base])
                    {
                        if (locs.isValueOnly(l))
                            continue;

                        const RootKind kind = locs.rootKind(l);

                        if (kind == RootKind::Unknown)
                            return true;

                        if (kind == RootKind::Param)
                        {
                            // A parameter may be given one; `this` is an instance of its method's class, and below it
                            // is what that class's instances hold
                            if (locs.keyOf(locs.rootOf(l)) != 0 or body.thisClass.empty())
                                return true;

                            if (locs.depth(l) > 0 and heldBelow(body.thisClass, l))
                                return true;

                            continue;
                        }

                        const ObjectSet& objects = objectsAt(l);

                        if (objects.empty() or std::any_of(objects.begin(), objects.end(), [this](LocId o) { return madeOutside(o); }))
                            return true;
                    }
                }

                return false;
            };

            for (const auto& [statement, ir] : bodies.statementBodies)
            {
                if (intoOutside(ir))
                    return true;
            }

            for (const auto& [name, ir] : bodies.followedBodies)
            {
                if (intoOutside(ir))
                    return true;
            }

            for (const auto& [name, ir] : bodies.otherBodies)
            {
                if (intoOutside(ir))
                    return true;
            }

            return false;
        }

        bool ProgramEffects::escapedObject(LocId object) const
        {
            return heap.escapedAll or locs.rootKind(object) == RootKind::Unknown or isInput(object) or heap.escaped.count(object) > 0;
        }

        void ProgramEffects::findHolders(const std::vector<Edge>& edges)
        {
            std::map<LocId, std::set<LocId>> storedAt;

            for (const auto& e : edges)
            {
                if (locs.rootKind(e.value) == RootKind::Site and locs.depth(e.value) == 0)
                    storedAt[e.value].insert(e.at);
            }

            for (const auto& [site, places] : storedAt)
            {
                if (places.size() == 1 and locs.rootKind(*places.begin()) != RootKind::Unknown and locs.rootKind(*places.begin()) != RootKind::Param)
                    heap.holderOf[site] = *places.begin();
            }

            // A table stored inside itself keeps its own name: a path of holders must end
            for (const auto& [site, places] : storedAt)
            {
                std::unordered_set<LocId> seen{site};
                LocId root = site;

                for (auto holder = heap.holderOf.find(root); holder != heap.holderOf.end(); holder = heap.holderOf.find(root))
                {
                    root = locs.rootOf(holder->second);

                    if (not seen.insert(root).second)
                    {
                        heap.holderOf.erase(holder);
                        break;
                    }
                }
            }

            // Renamed, a site is still what made it
            for (const auto& [site, holder] : heap.holderOf)
                heap.sitesNamed[objectNamed(site)].push_back(site);
        }

        LocId ProgramEffects::objectNamed(LocId site) const
        {
            auto memo = caches.namedObjects.find(site);

            if (memo != caches.namedObjects.end())
                return memo->second;

            // The path of its holders down from a root that is not one, entries as one key
            std::vector<LocId> ups;
            LocId root = site;

            for (auto holder = heap.holderOf.find(root); holder != heap.holderOf.end(); holder = heap.holderOf.find(root))
            {
                ups.push_back(holder->second);
                root = locs.rootOf(holder->second);
            }

            LocId named = root;

            for (auto up = ups.rbegin(); up != ups.rend(); ++up)
            {
                std::vector<LocId> path;

                for (LocId at = *up; locs.depth(at) > 0; at = locs.parent(at))
                    path.push_back(at);

                for (auto at = path.rbegin(); at != path.rend(); ++at)
                    named = locs.child(named, locs.isIndexKey(locs.keyOf(*at)) ? Locations::AnyKey : locs.keyOf(*at));
            }

            return caches.namedObjects[site] = named;
        }

        bool ProgramEffects::reachesAll(LocId l) const
        {
            return locs.deep(l) or heap.reachingAll.count(l) > 0;
        }

        void ProgramEffects::growAdded(LocId object) const
        {
            caches.addedAt.resize(std::max<size_t>(object + 1, caches.addedAt.size() * 2), 0);
        }

        void ProgramEffects::addFieldsOf(LocId object, KeyId key, std::vector<LocId>& out) const
        {
            auto add = [&](LocId o)
            {
                if (addedNow(o))
                    out.push_back(o);
            };

            // Nothing is known of what is inside these
            if (locs.rootKind(object) == RootKind::Unknown or isInput(object))
                add(object);

            auto fields = heap.fields.find(object);

            if (fields == heap.fields.end())
                return;

            if (key == Locations::AnyKey)
            {
                // Every field at once: the same objects are in many of them
                for (auto o : heap.successors.at(object))
                    add(o);

                return;
            }

            for (const KeyId k : {key, Locations::AnyKey})
            {
                auto held = fields->second.find(k);

                if (held != fields->second.end())
                {
                    for (auto o : held->second)
                        add(o);
                }
            }
        }

        ObjectSet ProgramEffects::reachableFrom(const ObjectSet& objects) const
        {
            // Many locations hold the same objects
            auto memo = caches.reachableOfSet.find(objects);

            if (memo != caches.reachableOfSet.end())
                return memo->second;

            std::vector<LocId> reached(objects.begin(), objects.end());

            const Caches::Round round(caches);

            for (auto o : reached)
                addedNow(o);

            // What is stored in `?` is in a field of what escaped (heap.anywhereContained): reached with the first
            // escaped object
            bool anywhereAdded = not heap.anywhereContained;

            // Each object once, whatever field of it holds it
            for (size_t at = 0; at < reached.size(); ++at)
            {
                if (not anywhereAdded and escapedObject(reached[at]))
                {
                    anywhereAdded = true;

                    for (auto o : heap.anywhere)
                    {
                        if (addedNow(o))
                            reached.push_back(o);
                    }
                }

                auto held = heap.successors.find(reached[at]);

                if (held == heap.successors.end())
                    continue;

                for (auto o : held->second)
                {
                    if (addedNow(o))
                        reached.push_back(o);
                }
            }

            return caches.reachableOfSet[objects] = ObjectSet(std::move(reached));
        }

        const ObjectSet& ProgramEffects::objectsAt(LocId l) const
        {
            auto memo = caches.objectsMemo.find(l);

            if (memo != caches.objectsMemo.end())
                return memo->second;

            ObjectSet out;

            if (locs.depth(l) == 0)
            {
                // A global is an object of its own besides what it holds: what it is given and what
                // is stored in it when nothing shows it holds a table
                if (locs.rootKind(l) == RootKind::Site)
                    out.insert(objectNamed(l));
                else if (locs.rootKind(l) != RootKind::Param)
                    out.insert(l);

                auto held = heap.holds.find(l);

                if (held != heap.holds.end())
                    out.insert(held->second);
            }
            else
            {
                const ObjectSet& parents = objectsAt(locs.parent(l));
                const KeyId key = locs.isParamKey(locs.keyOf(l)) ? Locations::AnyKey : locs.keyOf(l);

                // Many locations are the same field of the same objects
                auto [memoField, added] = caches.fieldOfSet.try_emplace({parents, key});

                if (added)
                {
                    std::vector<LocId> found;
                    const Caches::Round round(caches);

                    for (auto o : parents)
                        addFieldsOf(o, key, found);

                    memoField->second = ObjectSet(std::move(found));
                }

                out = memoField->second;

                // What is stored in `?` is in a field of what escaped, or of what is not known
                if (not heap.anywhereContained or parents.empty() or
                    std::any_of(parents.begin(), parents.end(), [this](LocId o) { return escapedObject(o); }))
                    out.insert(heap.anywhere);

                if (locs.deep(l))
                    out = reachableFrom(out);
            }

            return caches.objectsMemo[l] = std::move(out);
        }

        const ObjectSet& ProgramEffects::reachableAt(LocId l) const
        {
            auto memo = caches.reachableMemo.find(l);

            if (memo != caches.reachableMemo.end())
                return memo->second;

            return caches.reachableMemo[l] = reachableFrom(objectsAt(l));
        }

        ObjectSet ProgramEffects::objectsOf(LocId write) const
        {
            if (locs.depth(write) == 0)
            {
                ObjectSet objects{write};

                if (locs.rootKind(write) == RootKind::Unknown)
                    objects.insert(heap.escaped);

                return objects;
            }

            ObjectSet objects = reachesAll(write) ? reachableAt(locs.parent(write)) : objectsAt(locs.parent(write));

            // A slot of no object known: of a parameter, or of a value no table is seen in
            if (objects.empty())
                objects.insert(locs.rootOf(write));

            // Any object code not followed may reach
            if (objects.count(locs.unknown()))
                objects.insert(heap.escaped);

            return objects;
        }

        ObjectSet ProgramEffects::written(const std::vector<LocId>& writes) const
        {
            ObjectSet out;

            for (auto w : writes)
                out.insert(objectsOf(w));

            return out;
        }

        namespace
        {
            // The objects that reach each other through the heap, as one
            struct Components
            {
                std::unordered_map<LocId, uint32_t> of;      // An object that holds or is held: its component
                std::vector<std::vector<LocId>> members;
                std::vector<std::vector<uint32_t>> next;     // The other components it holds directly
            };

            // The heap's objects as dense ids, its strongly connected components (stronglyConnected), and
            // the components each holds directly
            Components componentsOf(const std::unordered_map<LocId, ObjectSet>& successors)
            {
                std::vector<LocId> nodes;
                std::unordered_map<LocId, uint32_t> dense;

                auto idOf = [&](LocId o) {
                    auto [it, added] = dense.try_emplace(o, static_cast<uint32_t>(nodes.size()));

                    if (added)
                        nodes.push_back(o);

                    return it->second;
                };

                for (const auto& [o, held] : successors)
                {
                    idOf(o);

                    for (auto h : held)
                        idOf(h);
                }

                const uint32_t n = static_cast<uint32_t>(nodes.size());
                std::vector<std::vector<uint32_t>> edges(n);

                for (const auto& [o, held] : successors)
                {
                    auto& out = edges[dense.at(o)];

                    for (auto h : held)
                        out.push_back(dense.at(h));
                }

                Components out;
                out.members = stronglyConnected(edges);

                // Each member from its dense id back to its object, in place
                static_assert(std::is_same_v<LocId, uint32_t>, "a component's members hold dense ids, then objects");
                std::vector<uint32_t> component(n);

                for (uint32_t c = 0; c < out.members.size(); ++c)
                {
                    for (auto& member : out.members[c])
                    {
                        component[member] = c;
                        member = nodes[member];
                    }
                }

                out.next.resize(out.members.size());

                for (uint32_t v = 0; v < n; ++v)
                {
                    out.of[nodes[v]] = component[v];

                    for (auto w : edges[v])
                    {
                        if (component[w] != component[v])
                            out.next[component[v]].push_back(component[w]);
                    }
                }

                for (auto& next : out.next)
                    sortUnique(next);

                return out;
            }
        }

        void ProgramEffects::resolveEdges(const std::vector<Edge>& all)
        {
            // The same edges come from every statement that calls the same functions
            std::unordered_set<uint64_t> seen;
            std::vector<Edge> edges;

            for (const auto& e : all)
            {
                // A value only is kept apart (Summary::valueEdges): it is no object
                assert(not locs.isValueOnly(e.value));

                if (seen.insert(packPair(e.at, e.value)).second)
                    edges.push_back(e);
            }

            findHolders(edges);

            // A location holding a value and all inside it: what a call not followed left, the two go
            // together through every summary. It stands for all that is reachable, a store for one slot
            for (const auto& e : edges)
            {
                if (locs.depth(e.at) == 0 or locs.keyOf(e.at) != Locations::AnyKey or locs.rootKind(e.value) == RootKind::Unknown)
                    continue;

                const LocId inside = locs.child(e.value, Locations::AnyKey);

                if (inside != e.value and seen.count(packPair(e.at, inside)))
                    heap.reachingAll.insert(e.at);
            }

            // What each location is given, every edge of it at once (an edge group): a location has thousands of them
            std::vector<EdgesAt> edgeGroups;
            std::unordered_map<LocId, size_t> edgeGroupAt;

            for (const auto& e : edges)
            {
                auto [it, added] = edgeGroupAt.try_emplace(e.at, edgeGroups.size());

                if (added)
                    edgeGroups.push_back({e.at, locs.depth(e.at) > 0 and reachesAll(e.at), {}, 0});

                edgeGroups[it->second].values.push_back(e.value);
            }

            // Each edge holds at every object its location may name, itself found through the edges.
            // All are read as the last round left them. What an edge group reads only grows: read the same
            // as when it was last made, it has nothing to add
            bool grew = true;

            while (grew)
            {
                grew = false;
                caches.objectsMemo.clear();
                caches.reachableMemo.clear();
                caches.reachableOfSet.clear();
                caches.fieldOfSet.clear();

                for (auto& group : edgeGroups)
                    grew = spread(group) or grew;
            }
        }

        bool ProgramEffects::spread(EdgesAt& group)
        {
            const bool all = group.all;
            const LocId at = group.at;

            auto given = [&](LocId value) -> const ObjectSet& { return all ? reachableAt(value) : objectsAt(value); };

            size_t read = 0;

            for (auto value : group.values)
                read += given(value).size();

            const bool slot = locs.depth(at) > 0 and locs.rootKind(at) != RootKind::Unknown;

            if (slot)
                read += all ? reachableAt(locs.parent(at)).size() : objectsAt(locs.parent(at)).size();

            if (read == group.read)
                return false;

            group.read = read;

            // All read above: nothing below reads anew
            std::vector<LocId> everyValue;

            {
                const Caches::Round round(caches);

                for (auto value : group.values)
                {
                    for (auto o : given(value))
                    {
                        if (addedNow(o))
                            everyValue.push_back(o);
                    }
                }
            }

            const ObjectSet values(std::move(everyValue));

            if (values.empty())
                return false;

            if (locs.rootKind(at) == RootKind::Unknown)
                return heap.anywhere.insert(values);

            if (locs.depth(at) == 0)
                return heap.holds[at].insert(values);

            const ObjectSet& parents = objectsAt(locs.parent(at));

            // A field named by a parameter may be any field
            const KeyId key = all or locs.isParamKey(locs.keyOf(at)) ? Locations::AnyKey : locs.keyOf(at);

            // The objects the location is a field of: what its parent may hold, all that is reachable from
            // it for a location that stands for all. No object known: it is in the global the path starts from
            ObjectSet root;
            const ObjectSet* held = &parents;

            if (parents.empty())
            {
                root.insert(locs.rootOf(at));
                held = &root;
            }
            else if (all)
                held = &reachableAt(locs.parent(at));

            bool grew = false;

            for (auto o : *held)
            {
                if (locs.rootKind(o) == RootKind::Unknown)
                    grew = heap.anywhere.insert(values) or grew;
                else if (heap.fields[o][key].insert(values))
                {
                    heap.successors[o].insert(values);
                    grew = true;
                }
            }

            return grew;
        }

        void ProgramEffects::findRegions()
        {
            // Every global: those defined, those assigned, those stored into
            std::set<std::string> globals = defs.rebinds;

            for (const auto& [name, count] : defs.defined)
                globals.insert(name);

            for (const auto& [object, fields] : heap.fields)
            {
                if (locs.rootKind(object) == RootKind::Global)
                    globals.insert(locs.nameOfRoot(object));
            }

            // The heap is whole now: objects that reach each other are one component, and a region is
            // the components it reaches, each once, not a walk of every object's fields per global
            const Components components = componentsOf(heap.successors);
            std::vector<uint32_t> seenAt(components.members.size(), 0);
            uint32_t round = 0;

            for (const auto& name : globals)
            {
                ObjectSet start = objectsAt(locs.global(name));
                start.insert(heap.anywhere);

                std::vector<LocId> found;
                std::vector<uint32_t> todo;

                ++round;

                for (auto o : start)
                {
                    auto c = components.of.find(o);

                    // In no component: it holds nothing
                    if (c == components.of.end())
                        found.push_back(o);
                    else if (seenAt[c->second] != round)
                    {
                        seenAt[c->second] = round;
                        todo.push_back(c->second);
                    }
                }

                while (not todo.empty())
                {
                    const uint32_t c = todo.back();
                    todo.pop_back();

                    found.insert(found.end(), components.members[c].begin(), components.members[c].end());

                    for (auto next : components.next[c])
                    {
                        if (seenAt[next] != round)
                        {
                            seenAt[next] = round;
                            todo.push_back(next);
                        }
                    }
                }

                ObjectSet reached(std::move(found));

                for (auto o : reached)
                    heap.reachedBy[o].insert(name);

                heap.regions[name] = std::move(reached);
            }
        }

        void ProgramEffects::findEscaped(const std::vector<LocId>& escapes, bool anything)
        {
            heap.escapedAll = anything;

            std::vector<LocId> start{locs.unknown()};
            start.insert(start.end(), heap.anywhere.begin(), heap.anywhere.end());

            for (const auto& [name, region] : heap.regions)
                start.insert(start.end(), region.begin(), region.end());

            for (auto e : escapes)
            {
                const ObjectSet& reached = reachableAt(e);
                start.insert(start.end(), reached.begin(), reached.end());
            }

            // The inputs the heap holds: nothing is known of them, the engine may hand them anywhere
            auto input = [&](LocId o)
            {
                if (isInput(o))
                    start.push_back(o);
            };

            for (const auto& [o, held] : heap.successors)
            {
                input(o);

                for (auto h : held)
                    input(h);
            }

            for (const auto& [root, held] : heap.holds)
            {
                input(root);

                for (auto h : held)
                    input(h);
            }

            heap.escaped = reachableFrom(ObjectSet(std::move(start)));

            // From here on, what is stored in `?` is held by the fields of what escaped only: every slot given what
            // such a field held has it in its own fields already (spread read it there)
            heap.anywhereContained = true;
            caches.objectsMemo.clear();
            caches.reachableMemo.clear();
            caches.reachableOfSet.clear();
            caches.fieldOfSet.clear();
        }

        bool ProgramEffects::staysInOwnTables(LocId write, const std::vector<Edge>& edges) const
        {
            if (locs.rootKind(write) != RootKind::Site or locs.deep(write))
                return false;

            std::vector<KeyId> path;

            for (LocId l = write; locs.depth(l) > 0; l = locs.parent(l))
                path.push_back(locs.keyOf(l));

            // A step's holders: the tables it may hold, and the paths that name them
            std::set<LocId> holders{locs.rootOf(write)};

            for (size_t step = path.size() - 1; step > 0; --step)
            {
                const KeyId key = path[step];
                std::set<LocId> next;

                for (const auto& e : edges)
                {
                    if (locs.depth(e.at) == 0 or not holders.count(locs.parent(e.at)))
                        continue;

                    if (key != Locations::AnyKey and locs.keyOf(e.at) != Locations::AnyKey and locs.keyOf(e.at) != key)
                        continue;

                    if (locs.deep(e.at) or locs.rootKind(e.value) != RootKind::Site or locs.depth(e.value) != 0)
                        return false;

                    next.insert(e.at);
                    next.insert(e.value);
                }

                holders = std::move(next);
            }

            return true;
        }

        std::string ProgramEffects::placeOf(const Statement* statement, unsigned line) const
        {
            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                for (const auto& s : bodies.programFiles[f])
                {
                    if (s.get() != statement)
                        continue;

                    const std::string origin = f < bodies.origins.size() ? pathOfOrigin(bodies.origins[f]) : "";

                    return (origin.empty() ? "line " : origin + ":") + std::to_string(line);
                }
            }

            return "line " + std::to_string(line);
        }

        std::string ProgramEffects::madeOfChange(const std::string& name, const std::map<std::string, std::vector<StatementPtr>>& making,
                                                 std::set<std::string>& seen) const
        {
            if (not seen.insert(name).second)
                return "";

            if (not invariant(name))
                return name;

            auto statements = making.find(name);

            if (statements == making.end())
                return "";

            for (const auto& s : statements->second)
            {
                for (const auto& read : effectsOf(s).reads)
                {
                    const std::string found = madeOfChange(read, making, seen);

                    if (not found.empty())
                        return found;
                }
            }

            return "";
        }

        void ProgramEffects::settleConsts(const std::vector<ObjectSet>& writers, const std::unordered_map<const Statement*, size_t>& writerOf,
                                          const std::vector<std::string>& writerNames)
        {
            // Who writes what, by object
            std::unordered_map<LocId, std::vector<size_t>> writersOf;
            std::set<size_t> writeAnything;

            for (size_t writer = 0; writer < writers.size(); ++writer)
            {
                for (auto object : writers[writer])
                {
                    if (locs.rootKind(object) == RootKind::Unknown)
                        writeAnything.insert(writer);
                    else
                        writersOf[object].push_back(writer);
                }
            }

            // All that may write what a global reaches
            auto writersReaching = [&](const std::string& name)
            {
                std::set<size_t> out = writeAnything;

                for (auto object : heap.regions[name])
                {
                    // It may be anything: all that is written may be in it
                    if (locs.rootKind(object) == RootKind::Unknown)
                    {
                        for (size_t writer = 0; writer < writers.size(); ++writer)
                        {
                            if (not writers[writer].empty())
                                out.insert(writer);
                        }

                        continue;
                    }

                    auto found = writersOf.find(object);

                    if (found != writersOf.end())
                        out.insert(found->second.begin(), found->second.end());
                }

                return out;
            };

            auto writtenElsewhere = [&](const std::string& name)
            {
                const auto reaching = writersReaching(name);
                return std::any_of(reaching.begin(), reaching.end(), [&](size_t writer) { return writer != writerOf.at(defs.definitionOf[name]); });
            };

            for (const auto& name : defs.consts)
            {
                if (definitions(name) == 1 and not defs.rebinds.count(name))
                    defs.invariantConsts.insert(name);
            }

            decisions.fileJoins.resize(bodies.programFiles.size());
            findUndecidedFiles();

            // A var of a file that runs more than once: each run of the file makes it anew, which only
            // shows when it holds an object (its identity). A scalar is as good as a const all the same
            std::set<std::string> newTableEachImport;

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                if (not bodies.runTwice[f])
                    continue;

                for (const auto& s : bodies.programFiles[f])
                {
                    const std::string name = s->kind() == AstKind::VariableStatement ? declaredBy(s) : "";

                    if (not name.empty() and heap.holds.count(locs.global(name)))
                        newTableEachImport.insert(name);
                }
            }

            // What will join which const, by the walk the pass does
            std::unordered_map<size_t, std::set<std::string>> joinedAmong;

            auto makes = [&](size_t writer, const std::string& name)
            {
                auto joined = joinedAmong.find(writer);
                return writer == writerOf.at(defs.definitionOf.at(name)) or (joined != joinedAmong.end() and joined->second.count(name) > 0);
            };

            // A constexpr is written by nothing else, so what it holds is done by the time anything
            // after it reads it: making it does not write what is made of it
            auto makesOrCameBefore = [&](size_t writer, const std::string& name)
            {
                return makes(writer, name) or std::any_of(defs.constexprs.begin(), defs.constexprs.end(), [&](const std::string& earlier)
                {
                    return earlier != name
                        and bodies.ranAt.at(defs.definitionOf.at(earlier)) < bodies.ranAt.at(defs.definitionOf.at(name))
                        and makes(writer, earlier);
                });
            };

            bool lost = true;

            while (lost)
            {
                lost = false;
                decisions.inferred.clear();
                joinedAmong.clear();

                // The vars as good as consts: defined once, never rebound, what they reach written by
                // no other statement, their own made of what is the same on every run (found again as
                // each one found makes more of them so). A statement that writes anything may write
                // any of them
                bool found = writeAnything.empty();

                while (found)
                {
                    found = false;

                    for (const auto& name : defs.vars)
                    {
                        if (decisions.inferred.count(name) or definitions(name) != 1 or defs.rebinds.count(name))
                            continue;

                        auto facts = bodies.topLevel.find(defs.definitionOf[name]);

                        if (facts == bodies.topLevel.end() or not onlyMakes(effectsFrom(facts->second), {name}))
                            continue;

                        if (writtenElsewhere(name) or newTableEachImport.count(name))
                            continue;

                        decisions.inferred.insert(name);
                        found = true;
                    }
                }

                for (size_t f = 0; f < bodies.programFiles.size(); ++f)
                {
                    const auto& file = bodies.programFiles[f];
                    decisions.fileJoins[f] = decided(f) ? walkFile(f) : std::vector<Join>(file.size());

                    for (size_t i = 0; i < file.size(); ++i)
                    {
                        if (decisions.fileJoins[f][i].joined)
                            joinedAmong[writerOf.at(file[i].get())] = decisions.fileJoins[f][i].open;
                    }
                }

                // A const is made once when what writes it, besides its definition, joins its run. Any
                // other runs on every run: what reads it was not made of what is the same, and a
                // statement that took it for so may no longer join
                for (auto it = defs.invariantConsts.begin(); it != defs.invariantConsts.end();)
                {
                    const auto reaching = writersReaching(*it);

                    const bool madeOnce = std::all_of(reaching.begin(), reaching.end(),
                                                      [&](size_t writer) { return makesOrCameBefore(writer, *it); });

                    if (madeOnce)
                        ++it;
                    else
                    {
                        it = defs.invariantConsts.erase(it);
                        lost = true;
                    }
                }
            }

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
                decisions.decidedText.push_back(fileFacts(f));

            checkConstexprs(writersReaching, makesOrCameBefore, writerOf, writerNames);
        }

        void ProgramEffects::findUndecidedFiles()
        {
            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                for (size_t other = 0; other < bodies.programFiles.size(); ++other)
                {
                    if (f != other and shapeIs(bodies.programFiles[f], bodies.programFiles[other]))
                    {
                        decisions.undecidedFiles.insert(f);
                        break;
                    }
                }
            }
        }

        void ProgramEffects::checkConstexprs(const std::function<std::set<size_t>(const std::string&)>& writersReaching,
                                             const std::function<bool(size_t, const std::string&)>& makesOrCameBefore,
                                             const std::unordered_map<const Statement*, size_t>& writerOf,
                                             const std::vector<std::string>& writerNames)
        {
            if (defs.constexprOrder.empty())
                return;

            // The statements that make each const or var: its definition, what joined it
            std::map<std::string, std::vector<StatementPtr>> making;
            std::unordered_map<const Statement*, size_t> fileOfStatement;
            std::unordered_map<size_t, StatementPtr> statementOfWriter;

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                const auto& file = bodies.programFiles[f];

                for (size_t i = 0; i < file.size(); ++i)
                {
                    const std::string declared = file[i]->kind() == AstKind::VariableStatement ? declaredBy(file[i]) : "";

                    if (not declared.empty())
                        making[declared].push_back(file[i]);

                    if (i < decisions.fileJoins[f].size() and decisions.fileJoins[f][i].joined)
                        making[declaredBy(file[decisions.fileJoins[f][i].target])].push_back(file[i]);

                    fileOfStatement[file[i].get()] = f;

                    auto writer = writerOf.find(file[i].get());

                    if (writer != writerOf.end())
                        statementOfWriter[writer->second] = file[i];
                }
            }

            for (const auto& name : defs.constexprOrder)
            {
                const Statement* definition = defs.definitionOf.at(name);
                const auto& token = static_cast<const VariableStatement*>(definition)->name;
                const std::string place = placeOf(definition, token.line);

                auto notProved = [&](const std::string& why)
                {
                    decisions.problems.push_back({name, place + ": constexpr `" + name + "` " + why});
                };

                if (definitions(name) != 1)
                {
                    notProved("is defined more than once");
                    continue;
                }

                if (defs.rebinds.count(name))
                {
                    notProved("is assigned besides its definition");
                    continue;
                }

                if (decisions.undecidedFiles.count(fileOfStatement.at(definition)))
                {
                    notProved("stands in a file the program cannot tell from another with the same statements");
                    continue;
                }

                // Nothing but what makes it may write what it reaches
                std::string outside;

                for (const size_t writer : writersReaching(name))
                {
                    if (makesOrCameBefore(writer, name))
                        continue;

                    outside = "may be written by " + writerNames[writer];

                    auto statement = statementOfWriter.find(writer);

                    if (statement == statementOfWriter.end())
                    {
                        outside += ": a function may run at any time";
                        break;
                    }

                    std::set<std::string> seen{name};
                    std::string change;

                    for (const auto& read : effectsOf(statement->second).reads)
                    {
                        change = madeOfChange(read, making, seen);

                        if (not change.empty())
                            break;
                    }

                    outside += change.empty() ? ", which is not part of making it: making it ends at the first statement that does something else"
                                              : ", which reads `" + change + "`: that is not the same on every run";
                    break;
                }

                if (not outside.empty())
                {
                    notProved(outside);
                    continue;
                }

                std::set<std::string> seen;
                const std::string change = madeOfChange(name, making, seen);

                if (not change.empty())
                {
                    notProved("reads `" + change + "`: that is not the same on every run");
                    continue;
                }

                const StatementEffects e = effectsOf(making.at(name).front());

                if (e.unknown)
                    notProved("calls something the compiler cannot follow");
                else if (not onlyMakes(e, {name}))
                    notProved("does more than make itself: its initializer writes or assigns something else");
            }
        }

        int ProgramEffects::joinTarget(const std::vector<StatementPtr>& file, size_t statement, const std::vector<size_t>& open) const
        {
            const StatementPtr& s = file[statement];

            if (not decisions.usable or not s)
                return NoJoin;

            switch (s->kind())
            {
                case AstKind::ExpressionStatement:
                case AstKind::ForStatement:
                case AstKind::ForInStatement:
                case AstKind::WhileStatement:
                case AstKind::IfStatement:
                case AstKind::BlockStatement:
                    break;

                default:
                    return NoJoin; // A definition is no part of making another
            }

            const StatementEffects e = effectsOf(s);

            std::set<std::string> openNames;

            for (auto o : open)
                openNames.insert(declaredBy(file[o]));

            if (not onlyMakes(e, openNames))
                return NoJoin;

            // It reads the consts whose data it writes (itself or through what it calls): the last
            // of those it reads is where it joins, after all it uses is made
            for (auto it = open.rbegin(); it != open.rend(); ++it)
            {
                if (not e.reads.count(declaredBy(file[*it])))
                    continue;

                // It would run there: what the program defines after that (a function in the run, one of
                // a file that runs later) is not there yet, whatever a pass may have made of its call
                const size_t at = bodies.ranAt.at(file[*it].get());

                for (const auto& name : e.reads)
                {
                    auto found = bodies.definedAt.find(name);

                    if (found != bodies.definedAt.end() and found->second > at)
                        return NoJoin;
                }

                return static_cast<int>(*it);
            }

            return NoJoin;
        }

        std::vector<Join> ProgramEffects::walkFile(size_t index) const
        {
            const std::vector<StatementPtr>& file = bodies.programFiles[index];

            // A file that runs more than once (a module imported twice, or imported by one) runs its
            // statements at each import: a statement that reads what it writes would give its first value
            // only, joined. Its constant entries are set the same at each import, those join as ever
            const bool twice = index < bodies.runTwice.size() and bodies.runTwice[index];

            // A constant entry joins its const on the same terms as any other statement: the const must
            // be one made once, else the fill runs on every run and closes the run like anything else
            return walkConsts(file,
                [this](const VariableStatement& v) { return v.isConst or decisions.inferred.count(v.name.text) > 0; },
                [this, &file](size_t target) { return defs.invariantConsts.count(declaredBy(file[target])) > 0; },
                [this, &file, twice](size_t statement, const std::vector<size_t>& open)
                {
                    if (not twice)
                        return joinTarget(file, statement, open);

                    // A constexpr is made once whatever runs its file
                    std::vector<size_t> once;

                    for (auto o : open)
                    {
                        if (defs.constexprs.count(declaredBy(file[o])))
                            once.push_back(o);
                    }

                    return once.empty() ? NoJoin : joinTarget(file, statement, once);
                }, true);
        }

        void ProgramEffects::findRunOrder(const FileImports& imports)
        {
            std::vector<bool> ran(bodies.programFiles.size(), false);
            bodies.runTwice.assign(bodies.programFiles.size(), false);
            size_t position = 0;

            std::function<void(size_t)> run = [&](size_t f)
            {
                if (ran[f])
                {
                    bodies.runTwice[f] = true;
                    return;
                }

                ran[f] = true;

                size_t next = 0;

                for (size_t i = 0; i < bodies.programFiles[f].size(); ++i)
                {
                    // A module runs at every import of it; its names exist from the first one on, so
                    // that is where what it defines is placed
                    while (f < imports.size() and next < imports[f].size() and imports[f][next].first == i)
                        run(imports[f][next++].second);

                    const StatementPtr& s = bodies.programFiles[f][i];
                    const std::string name = declaredBy(s);

                    bodies.ranAt[s.get()] = position;

                    if (not name.empty())
                        bodies.definedAt[name] = position;

                    ++position;
                }
            };

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                if (not ran[f])
                    run(f);
            }

            // A file that runs again runs all it imports again: only the first reach walks them
            std::vector<size_t> todo;

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                if (bodies.runTwice[f])
                    todo.push_back(f);
            }

            while (not todo.empty())
            {
                const size_t f = todo.back();
                todo.pop_back();

                if (f >= imports.size())
                    continue;

                for (const auto& [statement, imported] : imports[f])
                {
                    if (not bodies.runTwice[imported])
                    {
                        bodies.runTwice[imported] = true;
                        todo.push_back(imported);
                    }
                }
            }
        }

        int ProgramEffects::fileOf(const std::vector<StatementPtr>& statements) const
        {
            int found = NoFile;

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                if (not shapeIs(bodies.programFiles[f], statements))
                    continue;

                if (found >= 0)
                    return TwinFiles;

                found = static_cast<int>(f);
            }

            return found;
        }

        bool ProgramEffects::refuse(std::string why)
        {
            decisions.usable = false;
            decisions.refused = std::move(why);
            LOG_INFO(DOM, "Not analyzed: " << decisions.refused);
            return false;
        }

        void ProgramEffects::collectDefinitions(const std::vector<std::vector<StatementPtr>>& files, TopLevels& found)
        {
            for (const auto& file : files)
            {
                bodies.programFiles.emplace_back();

                for (const auto& s : file)
                {
                    if (not s)
                        continue;

                    bodies.programFiles.back().push_back(s);
                    found.returnsEarly = found.returnsEarly or holdsStatement(s, AstKind::ReturnStatement, Reach::Statements);
                    found.classBelow = found.classBelow or definesClassBelow(s);
                    found.hiddenCode = found.hiddenCode or namesMetamethod(s);

                    if (s->kind() == AstKind::VariableStatement)
                    {
                        auto v = std::static_pointer_cast<VariableStatement>(s);
                        ++defs.defined[v->name.text];
                        (v->isConst ? defs.consts : defs.vars).insert(v->name.text);
                        defs.definitionOf[v->name.text] = v.get();

                        if (v->isConstexpr and defs.constexprs.insert(v->name.text).second)
                            defs.constexprOrder.push_back(v->name.text);
                    }
                    else if (s->kind() == AstKind::FunctionStatement)
                    {
                        const std::string& name = std::static_pointer_cast<FunctionStatement>(s)->name.text;
                        ++defs.defined[name];
                        ++found.functions[name];
                    }
                    else if (s->kind() == AstKind::ClassStatement)
                    {
                        auto c = std::static_pointer_cast<ClassStatement>(s);
                        const std::string& className = c->name.text;

                        ++defs.defined[className];
                        found.classes.classes.insert(className);

                        for (auto methods = c->methods; not methods.empty(); methods.pop())
                        {
                            const std::string& method = methods.front()->name.text;
                            const std::string function = ClassModel::functionOf(className, method);

                            if (method == "init")
                                found.classes.withInit.insert(className);

                            found.classes.methods[method].push_back(function);
                            ++defs.defined[function];
                            ++found.functions[function];
                        }
                    }
                }
            }
        }

        std::string ProgramEffects::refusalBeforeBodies(const TopLevels& found) const
        {
            // Code runs behind a field read or a loop, which the IR does not show
            if (found.hiddenCode)
                return "a metamethod runs behind what the code shows";

            if (found.classBelow)
                return "a class is defined below the top level";

            if (not found.classes.classes.empty())
            {
                const std::string why = whyNotFollowed(bodies.programFiles, found.classes, found.functions);

                if (not why.empty())
                    return why;
            }

            for (const auto& name : found.classes.classes)
            {
                if (definitions(name) != 1)
                    return "a class is defined twice: `" + name + "`";
            }

            // What runs after it depends on what the bodies do not show
            if (found.returnsEarly)
                return "a return at the top level decides what runs after it";

            return "";
        }

        TypedNames ProgramEffects::typedGlobals() const
        {
            TypedNames out;

            for (const auto& file : bodies.programFiles)
            {
                for (const auto& s : file)
                {
                    if (s->kind() != AstKind::VariableStatement)
                        continue;

                    const auto variable = std::static_pointer_cast<VariableStatement>(s);

                    if (variable->type)
                        out[variable->name.text] = variable->type;
                }
            }

            return out;
        }

        void ProgramEffects::buildBodies(const ClassModel& classes, const TypedNames& typed,
                                         std::vector<std::pair<std::string, BodyIR>>& functionBodies)
        {
            functionBodies.clear();
            bodies.statementBodies.clear();
            bodies.closureBodies.clear();

            auto notDefined = [this](const std::string& name) { return isNotDefined(name); };

            auto noteRebinds = [this](const BodyIR& body)
            {
                for (const auto& [name, value] : body.rebinds)
                    defs.rebinds.insert(name);
            };

            for (const auto& file : bodies.programFiles)
            {
                for (const auto& s : file)
                {
                    if (s->kind() == AstKind::FunctionStatement)
                    {
                        auto f = std::static_pointer_cast<FunctionStatement>(s);
                        functionBodies.emplace_back(f->name.text, buildFunction(*f, locs, notDefined, natives, &classes, &typed));
                        noteRebinds(functionBodies.back().second);
                    }
                    else if (s->kind() != AstKind::ImportStatement)
                    {
                        if (s->kind() == AstKind::ClassStatement)
                        {
                            auto c = std::static_pointer_cast<ClassStatement>(s);

                            for (auto methods = c->methods; not methods.empty(); methods.pop())
                            {
                                const auto& m = methods.front();

                                functionBodies.emplace_back(ClassModel::functionOf(c->name.text, m->name.text),
                                                            buildMethod(*m, locs, notDefined, natives, &classes, &typed, c->name.text));
                                noteRebinds(functionBodies.back().second);
                            }
                        }

                        bodies.statementBodies.emplace_back(s.get(), buildTopLevel(s, locs, notDefined, natives, &classes, &typed));
                        noteRebinds(bodies.statementBodies.back().second);
                    }
                }
            }

            // The closures of every body, those of a closure included: each a body of its own, by its site's name
            auto closuresOf = [&](const BodyIR& made)
            {
                for (const auto& c : made.closures)
                {
                    std::vector<std::string> captured;

                    for (const auto& capture : c.captures)
                        captured.push_back(capture.name);

                    bodies.closureBodies.emplace_back(c.name, c.anonymous ? buildClosure(*c.anonymous, captured, locs, notDefined, natives, &classes, &typed) :
                                                                            buildClosure(*c.named, captured, locs, notDefined, natives, &classes, &typed));
                    noteRebinds(bodies.closureBodies.back().second);
                }
            };

            for (const auto& [name, body] : functionBodies)
                closuresOf(body);

            for (const auto& [statement, body] : bodies.statementBodies)
                closuresOf(body);

            // Grows as it is read: an index, not a reference
            for (size_t i = 0; i < bodies.closureBodies.size(); ++i)
            {
                BodyIR made = std::move(bodies.closureBodies[i].second);
                closuresOf(made);
                bodies.closureBodies[i].second = std::move(made);
            }
        }

        bool ProgramEffects::refuseReboundClasses(const ClassModel& classes)
        {
            for (const auto& name : classes.classes)
            {
                if (defs.rebinds.count(name))
                {
                    refuse("a class is assigned: `" + name + "`");
                    return true;
                }
            }

            return false;
        }

        void ProgramEffects::chooseFollowed(const std::map<std::string, int>& functions, std::vector<std::pair<std::string, BodyIR>>& functionBodies)
        {
            for (const auto& [name, count] : functions)
            {
                if (count == 1 and definitions(name) == 1 and not defs.rebinds.count(name))
                    bodies.followed.insert(name);
            }

            for (auto& [name, body] : functionBodies)
            {
                if (bodies.followed.count(name))
                    bodies.followedBodies.emplace(name, std::move(body));
                else
                    bodies.otherBodies.emplace_back(name, std::move(body));
            }

            for (auto& [name, body] : bodies.closureBodies)
            {
                bodies.closures.insert(name);
                bodies.followedBodies.emplace(name, std::move(body));
            }

            bodies.closureBodies.clear();
        }

        void ProgramEffects::summarize()
        {
            auto isFollowed = [this](const std::string& name) { return bodies.followed.count(name) > 0 or bodies.closures.count(name) > 0; };
            auto isDefined = [this](const std::string& name) { return not isNotDefined(name); };

            bodies.summaries = analysis::summarize(bodies.followedBodies, locs, isFollowed, isDefined, natives, decisions.collapsedValues);
        }

        void ProgramEffects::evaluateStatements(Writers& writers)
        {
            for (const auto& [statement, body] : bodies.statementBodies)
            {
                Summary summary = evaluate(body);

                writers.writerOf[statement] = writers.ownWrites.size();
                writers.names.push_back(placeOf(statement, statement->line));
                writers.ownWrites.emplace_back();

                for (const auto& w : summary.writes)
                    writers.ownWrites.back().push_back(w.at);

                writers.edges.insert(writers.edges.end(), summary.edges.begin(), summary.edges.end());
                writers.escapes.insert(writers.escapes.end(), summary.escapes.begin(), summary.escapes.end());
                writers.reachesAnything = writers.reachesAnything or summary.reachesAnything;
                bodies.topLevel.emplace(statement, std::move(summary));
            }

            writers.statements = writers.ownWrites.size();
        }

        void ProgramEffects::evaluateFunctions(Writers& writers)
        {
            auto notAParameter = [this](LocId l) { return locs.rootKind(l) != RootKind::Param; };

            auto addFunction = [&](const Summary& summary)
            {
                writers.ownWrites.emplace_back();
                writers.inOwnTables.emplace_back();

                for (const auto& w : summary.writes)
                {
                    if (notAParameter(w.at))
                    {
                        writers.ownWrites.back().push_back(w.at);

                        if (locs.depth(w.at) > 1 and staysInOwnTables(w.at, summary.edges))
                            writers.inOwnTables.back().insert(w.at);
                    }
                }

                for (const auto& e : summary.edges)
                {
                    if (notAParameter(e.at) and notAParameter(e.value))
                        writers.edges.push_back(e);
                }

                // What a parameter is given escaped already where a host calls it
                for (auto e : summary.escapes)
                {
                    if (notAParameter(e))
                        writers.escapes.push_back(e);
                }

                writers.reachesAnything = writers.reachesAnything or summary.reachesAnything;
            };

            for (const auto& [name, summary] : bodies.summaries)
            {
                if (bodies.closures.count(name))
                    continue;

                addFunction(summary);
                writers.names.push_back("function `" + name + "`");
            }

            for (const auto& [name, body] : bodies.otherBodies)
            {
                bodies.otherSummaries.push_back(evaluate(body));
                addFunction(bodies.otherSummaries.back());
                writers.names.push_back("function `" + name + "`");
            }
        }

        void ProgramEffects::dropWritesInOwnTables(Writers& writers) const
        {
            for (size_t i = writers.statements; i < writers.ownWrites.size(); ++i)
            {
                auto& writes = writers.ownWrites[i];
                const auto& own = writers.inOwnTables[i - writers.statements];

                writes.erase(std::remove_if(writes.begin(), writes.end(), [this, &own](LocId w)
                {
                    // Depth 1 is the table's own slot; deeper it must be in `own` (all made by this call)
                    return locs.rootKind(w) == RootKind::Site and (locs.depth(w) == 1 or own.count(w)) and not reachesAll(w);
                }), writes.end());
            }
        }

        bool ProgramEffects::analyze(const std::vector<std::vector<StatementPtr>>& files, const FileImports& imports,
                                     const std::vector<std::string>& fileOrigins, const NativeFacts& nativeFacts)
        {
            *this = ProgramEffects();

            bodies.origins = fileOrigins;
            natives = nativeFacts;

            TopLevels found;
            collectDefinitions(files, found);

            const std::string why = refusalBeforeBodies(found);

            if (not why.empty())
                return refuse(why);

            decisions.usable = true;

            findRunOrder(imports);

            // Every body and every statement: what they assign decides which functions are followed
            const TypedNames typed = typedGlobals();
            std::vector<std::pair<std::string, BodyIR>> functionBodies;

            buildBodies(found.classes, typed, functionBodies);

            // A native the program assigns is what it is given: a name of the program. The bodies are
            // read again for it, which assigns nothing new
            bool nativeRebound = false;

            for (const auto& name : defs.rebinds)
            {
                if (natives.declaration(name) != nullptr and isNotDefined(name))
                {
                    ++defs.defined[name];
                    nativeRebound = true;
                }
            }

            if (nativeRebound)
                buildBodies(found.classes, typed, functionBodies);

            if (refuseReboundClasses(found.classes))
                return false;

            // The roots of every name the program defines, a rebound native included: isInput tells an
            // input by them
            for (const auto& [name, count] : defs.defined)
                defs.definedRoots.insert(locs.global(name));

            chooseFollowed(found.functions, functionBodies);

            // bodyOf finds a statement's body from here on: a program refused gives none
            for (size_t i = 0; i < bodies.statementBodies.size(); ++i)
                bodies.statementBodyAt[bodies.statementBodies[i].first] = i;

            summarize();

            Writers writers;
            evaluateStatements(writers);
            evaluateFunctions(writers);

            resolveEdges(writers.edges);
            findRegions();
            findEscaped(writers.escapes, writers.reachesAnything);

            dropWritesInOwnTables(writers);

            // The objects each writer writes into, the heap whole
            std::vector<ObjectSet> writtenBy;

            for (const auto& writes : writers.ownWrites)
                writtenBy.push_back(written(writes));

            settleConsts(writtenBy, writers.writerOf, writers.names);

            return true;
        }

        StatementEffects ProgramEffects::effectsOf(const StatementPtr& statement) const
        {
            if (not decisions.usable)
            {
                StatementEffects effects;
                effects.unknown = true;
                return effects;
            }

            return effectsFrom(summaryOfStatement(statement));
        }

        bool ProgramEffects::invariant(const std::string& name) const
        {
            if (not decisions.usable or defs.rebinds.count(name))
                return false;

            if (defs.invariantConsts.count(name) or bodies.followed.count(name))
                return true;

            if (natives.declaration(name) != nullptr and definitions(name) == 0)
                return true;

            return decisions.inferred.count(name) > 0;
        }

        bool ProgramEffects::onlyMakes(const StatementEffects& effects, const std::set<std::string>& targets) const
        {
            if (not decisions.usable or effects.unknown or not effects.rebinds.empty())
                return false;

            // A target says what it may write. What it reads must be the same on every run: a const that
            // is not does not become so by being open, only a var in the making may read itself
            for (const auto& name : effects.reads)
            {
                if (not invariant(name) and (not targets.count(name) or defs.consts.count(name)))
                    return false;
            }

            for (auto object : written(effects.writes))
            {
                const RootKind kind = locs.rootKind(object);

                // A global never defined is an input, whoever holds it
                if (kind == RootKind::Unknown or kind == RootKind::Param or isInput(object))
                    return false;

                // What the targets reach: theirs to make, whoever else reaches it (whatever reaches it
                // later in a run sees it made, as it did)
                auto reached = heap.reachedBy.find(object);

                if (reached != heap.reachedBy.end() and
                    std::any_of(targets.begin(), targets.end(), [&](const std::string& t) { return reached->second.count(t) > 0; }))
                    continue;

                // Else made by itself: reached by no global, not even as a `?` one holds
                if (kind != RootKind::Site or reached != heap.reachedBy.end() or (heap.reachedBy.count(locs.unknown()) > 0 and escapedObject(object)))
                    return false;
            }

            return true;
        }

        bool ProgramEffects::idempotent(const StatementPtr& statement) const
        {
            if (not decisions.usable)
                return false;

            const Summary& summary = summaryOfStatement(statement);

            // A rebind or a call not followed is no write, and nothing shows it the same on every run
            if (summary.unknown or not summary.rebinds.empty())
                return false;

            for (const auto& w : summary.writes)
            {
                if (not w.idempotence.shape)
                    return false;

                for (const auto& name : w.idempotence.needsGlobals)
                {
                    if (not invariant(name))
                        return false;
                }
            }

            return true;
        }

        const Summary* ProgramEffects::summaryOf(const std::string& function) const
        {
            auto it = bodies.summaries.find(function);
            return it == bodies.summaries.end() ? nullptr : &it->second;
        }

        std::vector<std::string> ProgramEffects::writtenTexts(const StatementPtr& statement) const
        {
            if (not decisions.usable)
                return {locs.text(locs.unknown())};

            const std::vector<LocId> writes = effectsOf(statement).writes;

            // Each as it is written, and as a slot of each object it names
            std::vector<LocId> all = writes;

            for (auto w : writes)
            {
                // `?` is any slot of what escaped
                if (locs.depth(w) == 0 and locs.rootKind(w) != RootKind::Unknown)
                    continue;

                const KeyId key = locs.depth(w) == 0 or reachesAll(w) ? Locations::AnyKey : locs.keyOf(w);

                for (auto object : objectsOf(w))
                    all.push_back(locs.rootKind(object) == RootKind::Unknown ? object : locs.child(object, key));
            }

            sortUnique(all);
            return textsOf(locs, all);
        }

        const Summary* ProgramEffects::summaryOfBody(const BodyIR& body) const
        {
            if (not decisions.usable)
                return nullptr;

            auto& map = caches.summaryOfBody;

            if (map.empty())
            {
                for (const auto& [statement, ir] : bodies.statementBodies)
                {
                    auto found = bodies.topLevel.find(statement);

                    if (found != bodies.topLevel.end())
                        map[&ir] = &found->second;
                }

                for (const auto& [name, ir] : bodies.followedBodies)
                    map[&ir] = summaryOf(name);

                for (size_t i = 0; i < bodies.otherSummaries.size(); ++i)
                    map[&bodies.otherBodies[i].second] = &bodies.otherSummaries[i];
            }

            auto found = map.find(&body);
            return found == map.end() ? nullptr : found->second;
        }

        std::vector<std::string> ProgramEffects::valueTexts(const BodyIR& body, ValueId v) const
        {
            const Summary* summary = summaryOfBody(body);

            if (not summary or v >= summary->valueLocs.size())
                return {};

            return textsOf(locs, summary->valueLocs[v]);
        }

        bool ProgramEffects::holdField(LocId object, KeyId key, uint8_t bits) const
        {
            HeldValues& held = caches.held;
            uint8_t& slot = held.fields[object][key];

            if ((slot | bits) == slot)
                return false;

            slot |= bits;
            held.anyField[object] |= bits;
            return true;
        }

        bool ProgramEffects::hold(LocId at, uint8_t bits, GrownSlots* grown) const
        {
            HeldValues& held = caches.held;

            auto addAnywhere = [&]()
            {
                if ((held.anywhere | bits) == held.anywhere)
                    return false;

                held.anywhere |= bits;

                if (grown)
                    grown->anywhere = true;

                return true;
            };

            if (bits == 0)
                return false;

            if (locs.rootKind(at) == RootKind::Unknown)
                return addAnywhere();

            if (locs.depth(at) == 0)
            {
                uint8_t& own = held.own[at];
                const uint8_t before = own;
                own |= bits;
                return own != before;
            }

            const bool all = reachesAll(at);
            const KeyId key = all or locs.isParamKey(locs.keyOf(at)) ? Locations::AnyKey : locs.keyOf(at);

            auto holdIn = [&](LocId o)
            {
                if (locs.rootKind(o) == RootKind::Unknown)
                    return addAnywhere();

                if (not holdField(o, key, bits))
                    return false;

                if (grown)
                    grown->fields.emplace_back(o, key);

                return true;
            };

            const ObjectSet& parents = all ? reachableAt(locs.parent(at)) : objectsAt(locs.parent(at));

            // As spread: no object known, it is in the root the path starts from
            if (parents.empty())
                return holdIn(locs.rootOf(at));

            bool grew = false;

            for (auto o : parents)
                grew = holdIn(o) or grew;

            return grew;
        }

        uint8_t ProgramEffects::heldInSlot(LocId l) const
        {
            const HeldValues& held = caches.held;

            if (locs.deep(l) or locs.rootKind(l) == RootKind::Unknown)
                return HeldAnything;

            const ObjectSet& parents = objectsAt(locs.parent(l));

            // A field of nothing known
            if (parents.empty())
                return HeldAnything;

            const KeyId key = locs.isParamKey(locs.keyOf(l)) ? Locations::AnyKey : locs.keyOf(l);
            uint8_t bits = 0;

            for (auto o : parents)
            {
                if (locs.rootKind(o) == RootKind::Unknown or isInput(o))
                {
                    bits |= HeldAnything;
                    continue;
                }

                // What was stored in `?` is in a field of what escaped
                if (escapedObject(o))
                    bits |= held.anywhere;

                // Any key reads every field
                if (key == Locations::AnyKey)
                {
                    auto any = held.anyField.find(o);

                    if (any != held.anyField.end())
                        bits |= any->second;

                    continue;
                }

                auto fields = held.fields.find(o);

                if (fields == held.fields.end())
                    continue;

                // A field: itself, and what was stored under any key
                auto field = fields->second.find(key);

                if (field != fields->second.end())
                    bits |= field->second;

                auto anyKey = fields->second.find(Locations::AnyKey);

                if (anyKey != fields->second.end())
                    bits |= anyKey->second;
            }

            return bits;
        }

        void ProgramEffects::findHeldValues() const
        {
            HeldValues& held = caches.held;
            held.made = true;

            // The edges of the program, as the writers have them: a function's of its parameters are only
            // known at a call, where its caller's summary has them
            std::vector<const Edge*> values;
            std::vector<const Edge*> copies;

            auto take = [&](const Summary& summary, bool ofFunction)
            {
                // Code the analysis does not follow writes `?` and leaves no edge of what it stores: what it reaches
                // (heap.escaped) may hold anything
                held.tainted = held.tainted or summary.wide or std::any_of(summary.writes.begin(), summary.writes.end(), [this](const Write& w)
                {
                    return locs.rootKind(w.at) == RootKind::Unknown;
                });

                auto mine = [&](const Edge& e)
                {
                    return not ofFunction or (locs.rootKind(e.at) != RootKind::Param and locs.rootKind(e.value) != RootKind::Param);
                };

                for (const auto& e : summary.valueEdges)
                {
                    if (mine(e))
                        values.push_back(&e);
                }

                // A slot given what another holds: what it holds besides objects goes along
                for (const auto& e : summary.edges)
                {
                    if (mine(e) and locs.depth(e.value) > 0)
                        copies.push_back(&e);
                }
            };

            for (const auto& [statement, summary] : bodies.topLevel)
                take(summary, false);

            // A closure's is taken where it is called
            for (const auto& [name, summary] : bodies.summaries)
            {
                if (not bodies.closures.count(name))
                    take(summary, true);
            }

            for (const auto& summary : bodies.otherSummaries)
                take(summary, true);

            // A write into an object the program did not make may run listeners of the program: as a `?` write,
            // what escaped may hold anything (a global given anything stays code not followed's alone)
            const bool reached = held.tainted or writesIntoOutside();

            if (reached and heap.escapedAll)
                held.anywhere |= HeldAnything;
            else if (reached)
            {
                for (auto o : heap.escaped)
                {
                    if (locs.rootKind(o) != RootKind::Unknown)
                        holdField(o, Locations::AnyKey, HeldAnything);
                }
            }

            // The same edge comes in many summaries: each once
            std::vector<std::pair<LocId, uint8_t>> given;

            given.reserve(values.size());

            for (const Edge* e : values)
                given.emplace_back(e->at, locs.rootKind(e->value) == RootKind::None ? HeldNone : HeldPlain);

            sortUnique(given);

            for (const auto& [at, bits] : given)
                hold(at, bits);

            // A copy by what it copies: what a slot holds is found once, and held at each slot given it
            struct Copy
            {
                LocId value;
                std::vector<LocId> to;
            };

            std::vector<std::pair<LocId, LocId>> edges;
            std::vector<Copy> group;

            edges.reserve(copies.size());

            for (const Edge* e : copies)
                edges.emplace_back(e->value, e->at);

            sortUnique(edges);

            for (const auto& [value, at] : edges)
            {
                if (group.empty() or group.back().value != value)
                    group.push_back({value, {}});

                group.back().to.push_back(at);
            }

            // Who reads what a copy copies (heldInSlot): by object, the copies of a field of it by its key, those
            // of every field under any key; and those of an object that escaped, what `?` holds
            std::unordered_map<LocId, std::unordered_map<KeyId, std::vector<uint32_t>>> readers;
            std::vector<uint32_t> readAnywhere;

            for (uint32_t i = 0; i < group.size(); ++i)
            {
                const LocId l = group[i].value;

                // Anything, whatever grows
                if (locs.deep(l) or locs.rootKind(l) == RootKind::Unknown)
                    continue;

                const KeyId key = locs.isParamKey(locs.keyOf(l)) ? Locations::AnyKey : locs.keyOf(l);
                bool anywhere = false;

                for (auto o : objectsAt(locs.parent(l)))
                {
                    if (locs.rootKind(o) == RootKind::Unknown or isInput(o))
                        continue;

                    anywhere = anywhere or escapedObject(o);
                    readers[o][key].push_back(i);
                }

                if (anywhere)
                    readAnywhere.push_back(i);
            }

            // Every copy once with what its slot holds now, then again with what a slot it reads grew by,
            // until nothing is added. What a copy held already is not held again: its slots have it
            std::vector<uint8_t> copied(group.size(), 0);
            std::vector<uint8_t> pending(group.size(), 0);
            std::vector<uint32_t> queue(group.size());
            std::vector<bool> queued(group.size(), true);
            GrownSlots grown;

            for (uint32_t i = 0; i < group.size(); ++i)
            {
                pending[i] = heldInSlot(group[i].value);
                queue[i] = static_cast<uint32_t>(group.size()) - 1 - i;
            }

            auto give = [&](const std::vector<uint32_t>& list, uint8_t bits)
            {
                for (auto i : list)
                {
                    const uint8_t had = copied[i] | pending[i];

                    if ((had | bits) == had)
                        continue;

                    pending[i] |= bits;

                    if (not queued[i])
                    {
                        queued[i] = true;
                        queue.push_back(i);
                    }
                }
            };

            while (not queue.empty())
            {
                const uint32_t i = queue.back();
                queue.pop_back();
                queued[i] = false;

                const uint8_t bits = copied[i] | pending[i];
                pending[i] = 0;

                if (bits == copied[i])
                    continue;

                copied[i] = bits;
                grown.fields.clear();
                grown.anywhere = false;

                for (auto at : group[i].to)
                    hold(at, bits, &grown);

                if (grown.anywhere)
                    give(readAnywhere, held.anywhere);

                for (const auto& [o, key] : grown.fields)
                {
                    auto r = readers.find(o);

                    if (r == readers.end())
                        continue;

                    const auto& fields = held.fields.at(o);
                    const uint8_t anyField = held.anyField.at(o);

                    // A reader of every field reads them all; one of a field, itself and what is under any key
                    if (key == Locations::AnyKey)
                    {
                        const uint8_t underAny = fields.at(Locations::AnyKey);

                        for (const auto& [k, list] : r->second)
                            give(list, k == Locations::AnyKey ? anyField : underAny);

                        continue;
                    }

                    auto own = r->second.find(key);

                    if (own != r->second.end())
                        give(own->second, fields.at(key));

                    auto any = r->second.find(Locations::AnyKey);

                    if (any != r->second.end())
                        give(any->second, anyField);
                }
            }
        }

        ProgramEffects::ObjectKinds ProgramEffects::kindsOf(const BodyIR& body, ValueId v) const
        {
            ObjectKinds out;
            const Summary* summary = summaryOfBody(body);

            if (not summary or v >= summary->valueLocs.size())
                return out;

            if (not caches.held.made)
                findHeldValues();

            const auto& at = summary->valueLocs[v];

            bool surely = not at.empty();  // Nothing known of a value that names nothing
            uint8_t bits = 0;

            // A list, a native's list or table, a closure: no instance
            auto addSite = [&](LocId site)
            {
                switch (locs.siteKind(site))
                {
                    case SiteKind::Instance: out.classes.insert(locs.siteClass(site)); break;
                    case SiteKind::Table: out.classes.insert("{}"); break;
                    default: surely = false; break;
                }

                return true;
            };

            // `this` is an instance of its method's class. A type specifier converts what the call is given
            // or stops the script: none only for `T?`, an instance only for a table
            auto paramKinds = [&](LocId l) -> uint8_t
            {
                if (locs.depth(l) > 0)
                    return HeldAnything;

                const uint32_t param = locs.keyOf(l);  // Of a parameter's root: its index

                if (param == 0 and not body.thisClass.empty())
                {
                    out.classes.insert(body.thisClass);
                    return 0;
                }

                const TypeSpec* type = param < body.paramTypes.size() ? body.paramTypes[param].get() : nullptr;

                if (not type or type->kind == TypeSpec::Kind::Any)
                    return HeldAnything;

                if (type->kind == TypeSpec::Kind::Table)
                    out.classes.insert("{}");
                else
                    surely = false;

                return type->optional ? HeldNone : 0;
            };

            // The sites an object is: itself, or those that go by its name
            auto addSitesOf = [&](LocId object)
            {
                if (locs.rootKind(object) == RootKind::Site and locs.depth(object) == 0)
                    return addSite(object);

                auto named = heap.sitesNamed.find(object);
                bool any = false;

                if (named != heap.sitesNamed.end())
                {
                    for (auto site : named->second)
                        any = addSite(site) or any;
                }

                return any;
            };

            // A read of an entry in range: its none is that of an absent entry, the entry's own is in its slot
            const bool entry = inRange(body, v);

            for (auto l : at)
            {
                const RootKind kind = locs.rootKind(l);

                if (kind == RootKind::None and entry)
                    continue;

                if (kind == RootKind::None)
                    bits |= HeldNone;
                else if (kind == RootKind::Plain)
                    bits |= HeldPlain;
                else if (kind == RootKind::Unknown)
                    bits |= HeldAnything;
                else if (kind == RootKind::Param)
                    bits |= paramKinds(l);
                else
                {
                    const uint8_t inSlot = locs.depth(l) > 0 ? heldInSlot(l) : 0;
                    const ObjectSet& objects = objectsAt(l);

                    // A slot that holds nothing seen
                    bits |= objects.empty() and inSlot == 0 ? HeldAnything : inSlot;

                    for (auto o : objects)
                    {
                        if (locs.rootKind(o) == RootKind::Unknown or isInput(o))
                        {
                            bits |= HeldAnything;
                            continue;
                        }

                        // A global may have been given anything by code not followed
                        if (locs.depth(o) == 0 and locs.rootKind(o) == RootKind::Global and caches.held.tainted)
                            bits |= HeldAnything;

                        if (locs.depth(o) == 0)
                        {
                            auto own = caches.held.own.find(o);

                            if (own != caches.held.own.end())
                                bits |= own->second;
                        }

                        // A global's own value, no site: not an instance seen
                        if (not addSitesOf(o))
                            surely = false;
                    }
                }
            }

            // Whether a location may be a plain value (a string, a number), as the bits above tell it
            auto plainAt = [&](LocId l)
            {
                const RootKind kind = locs.rootKind(l);

                if (locs.isValueOnly(l))
                    return kind == RootKind::Plain;

                if (kind == RootKind::Unknown)
                    return true;

                // Not known, but `this`
                if (kind == RootKind::Param)
                    return not (locs.depth(l) == 0 and locs.keyOf(l) == 0 and not body.thisClass.empty());

                const uint8_t inSlot = locs.depth(l) > 0 ? heldInSlot(l) : 0;
                const ObjectSet& objects = objectsAt(l);

                if ((inSlot & (HeldPlain | HeldAnything)) or (objects.empty() and inSlot == 0))
                    return true;

                for (auto o : objects)
                {
                    if (locs.rootKind(o) == RootKind::Unknown or isInput(o))
                        return true;

                    if (locs.depth(o) == 0 and locs.rootKind(o) == RootKind::Global and caches.held.tainted)
                        return true;

                    if (locs.depth(o) == 0)
                    {
                        auto own = caches.held.own.find(o);

                        if (own != caches.held.own.end() and (own->second & (HeldPlain | HeldAnything)))
                            return true;
                    }
                }

                return false;
            };

            // A read of a field or an entry of what may be a plain value is plain itself (a string's character; of
            // another, the read stops the script): its locations name only the objects it may read into. The
            // values it was read from, through the phis that joined them and the reads they were read by
            {
                std::vector<ValueId> stack{v};
                std::set<ValueId> seen{v};
                bool readOfPlain = false;

                auto visit = [&](ValueId u)
                {
                    if (u < body.nodes.size() and seen.insert(u).second)
                        stack.push_back(u);
                };

                while (not stack.empty() and not readOfPlain)
                {
                    const ValueId u = stack.back();
                    stack.pop_back();

                    const Node& n = body.nodes[u];

                    if (n.op == Op::Phi)
                    {
                        for (auto in : n.in)
                            visit(in);
                    }
                    else if (n.op == Op::Field and not n.in.empty() and n.in[0] < summary->valueLocs.size())
                    {
                        const ValueId base = n.in[0];

                        readOfPlain = std::any_of(summary->valueLocs[base].begin(), summary->valueLocs[base].end(), plainAt);
                        visit(base);
                    }
                }

                if (readOfPlain)
                    bits |= HeldPlain;
            }

            // What code not followed reaches is not known: nothing is proved
            const bool blind = caches.held.tainted and heap.escapedAll;

            out.mayBeNone = (bits & (HeldNone | HeldAnything)) != 0 or blind;
            out.surelyInstance = surely and bits == 0 and not blind;
            return out;
        }

        bool ProgramEffects::inRange(const BodyIR& body, ValueId v) const
        {
            const Summary* summary = summaryOfBody(body);

            if (not summary or v >= body.nodes.size())
                return false;

            const Node& read = body.nodes[v];

            if (read.op != Op::Field or read.inRangeOf == NoValue or read.loopId == 0 or read.loopId > summary->countedLoopWrites.size() or
                read.inRangeOf >= summary->valueLocs.size())
                return false;

            auto [memo, added] = caches.inRange.try_emplace({&body, v}, false);

            if (not added)
                return memo->second;

            return memo->second = entryInRange(*summary, read);
        }

        bool ProgramEffects::entryInRange(const Summary& summary, const Node& read) const
        {
            // A site of a list made by a literal: a native's may be a table, whose int keys need not run from 0
            auto list = [this](LocId site) { return locs.siteKind(site) == SiteKind::List; };

            // The objects t may be, each a list of the program. None has no entry to read: len of it raises. A
            // plain value may be a string, whose character is no entry a list holds: nothing is said
            ObjectSet lists;

            for (auto l : summary.valueLocs[read.inRangeOf])
            {
                if (locs.isValueOnly(l) and locs.rootKind(l) == RootKind::Plain)
                    return false;

                if (locs.isValueOnly(l))
                    continue;

                // A parameter is not known, nor what code not followed gave
                if (locs.rootKind(locs.rootOf(l)) == RootKind::Param or locs.rootKind(l) == RootKind::Unknown)
                    return false;

                for (auto o : objectsAt(l))
                {
                    if (locs.rootKind(o) == RootKind::Unknown or isInput(o))
                        return false;

                    if (locs.rootKind(o) == RootKind::Site and locs.depth(o) == 0)
                    {
                        if (not list(o))
                            return false;
                    }
                    else
                    {
                        // An object named by where it is stored: the sites it stands for. A global's own value has none
                        auto named = heap.sitesNamed.find(o);

                        if (named == heap.sitesNamed.end() or not std::all_of(named->second.begin(), named->second.end(), list))
                            return false;
                    }

                    lists.insert(o);
                }
            }

            if (lists.empty())
                return false;

            const bool escaped = std::any_of(lists.begin(), lists.end(), [this](LocId o) { return escapedObject(o); });

            for (auto w : summary.countedLoopWrites[read.loopId - 1])
            {
                // A parameter of the body may be one of the lists, made by an earlier call of it
                if (locs.rootKind(locs.rootOf(w)) == RootKind::Param)
                    return false;

                for (auto o : objectsOf(w))
                {
                    // Code not followed may change the length of what escaped, and so may listeners a write into an
                    // object the program did not make runs (a component's proxy)
                    if (lists.count(o) or (madeOutside(o) and escaped))
                        return false;
                }
            }

            return true;
        }

        bool ProgramEffects::blind() const
        {
            if (not caches.held.made)
                findHeldValues();

            return caches.held.tainted and heap.escapedAll;
        }

        bool ProgramEffects::classesOfObject(LocId object, std::set<std::string>& into) const
        {
            if (locs.rootKind(object) == RootKind::Unknown or isInput(object))
                return false;

            // A global may have been given anything by code not followed
            if (locs.depth(object) == 0 and locs.rootKind(object) == RootKind::Global and caches.held.tainted)
                return false;

            // A list is a table: what has no field, a closure, adds nothing
            auto add = [&](LocId site)
            {
                switch (locs.siteKind(site))
                {
                    case SiteKind::Instance: into.insert(locs.siteClass(site)); break;
                    case SiteKind::Table:
                    case SiteKind::List: into.insert("{}"); break;
                    case SiteKind::Native: into.insert("*"); break;
                    case SiteKind::Closure: break;
                }
            };

            if (locs.rootKind(object) == RootKind::Site and locs.depth(object) == 0)
            {
                add(object);
                return true;
            }

            // The sites that go by its name; a global's own value has none
            auto named = heap.sitesNamed.find(object);

            if (named == heap.sitesNamed.end() or named->second.empty())
                return false;

            for (auto site : named->second)
                add(site);

            return true;
        }

        ClassSet ProgramEffects::classSetOf(const std::set<std::string>& classes) const
        {
            auto [it, added] = caches.classSets.try_emplace(classes);

            if (added)
                it->second = std::make_shared<const std::set<std::string>>(classes);

            return it->second;
        }

        ClassSet ProgramEffects::targetClassesOf(const BodyIR& body, ValueId object) const
        {
            const Summary* summary = summaryOfBody(body);

            // A value that names nothing: nothing is known of it
            if (not summary or object >= summary->valueLocs.size() or summary->valueLocs[object].empty() or blind())
                return nullptr;

            std::set<std::string> classes;

            for (auto l : summary->valueLocs[object])
            {
                const RootKind kind = locs.rootKind(l);

                // None or a plain value has no field: the write stops the script
                if (locs.isValueOnly(l))
                    continue;

                if (kind == RootKind::Unknown or kind == RootKind::Input)
                    return nullptr;

                if (kind == RootKind::Param)
                {
                    // `this`, whose root's key is its index
                    if (locs.depth(l) == 0 and locs.keyOf(l) == 0 and not body.thisClass.empty())
                    {
                        classes.insert(body.thisClass);
                        continue;
                    }

                    return nullptr;
                }

                // A slot code not followed may have filled, or one nothing is seen in
                if (locs.depth(l) > 0 and (heldInSlot(l) & HeldAnything))
                    return nullptr;

                const ObjectSet& objects = objectsAt(l);

                if (objects.empty())
                    return nullptr;

                for (auto o : objects)
                {
                    if (not classesOfObject(o, classes))
                        return nullptr;
                }
            }

            return classes.count("*") ? nullptr : classSetOf(classes);
        }

        FieldWrites ProgramEffects::fieldWritesOf(const BodyIR& body, const Expression* call) const
        {
            const Summary* summary = summaryOfBody(body);

            if (not summary or not call or not body.valueOf.count(call))
                return nullptr;

            std::vector<ValueId> made;

            for (ValueId v = 0; v < body.nodes.size(); ++v)
            {
                if (body.nodes[v].origin == call)
                    made.push_back(v);
            }

            return fieldWritesOfMade(body, *summary, made);
        }

        FieldWrites ProgramEffects::fieldWritesOfMade(const BodyIR& body, const Summary& summary, const std::vector<ValueId>& made) const
        {
            if (blind())
                return nullptr;

            // A field the location names, "*" for any
            auto fieldOf = [this](LocId w) -> std::string
            {
                const KeyId key = locs.keyOf(w);
                return reachesAll(w) or key == Locations::AnyKey or locs.isParamKey(key) ? "*" : locs.keyName(key);
            };

            // A named field of the root itself, not all that is reachable from it
            auto ownField = [this](LocId w)
            {
                return locs.depth(w) == 1 and not reachesAll(w) and locs.keyOf(w) != Locations::AnyKey and not locs.isParamKey(locs.keyOf(w));
            };

            // The object a class called makes: nothing held it before the call. Its site is every object that call
            // ever made, so a write rooted there is into the new one only when nothing else the call is handed (an
            // argument, what a closure handed captures) may be one of them: an object of an earlier run of it
            std::set<LocId> fresh;
            std::set<ValueId> literals;

            for (auto v : made)
            {
                const Node& n = body.nodes[v];

                if (n.op == Op::Literal and locs.siteKind(n.site) == SiteKind::Instance)
                {
                    fresh.insert(n.site);
                    literals.insert(v);
                }
            }

            // Whether a value may be, or a closure it may be may capture, an object of a fresh site
            std::set<LocId> closuresSeen;
            std::function<bool(ValueId)> holdsFresh = [&](ValueId u)
            {
                if (u >= summary.valueLocs.size())
                    return true;

                for (auto l : summary.valueLocs[u])
                {
                    if (fresh.count(l))
                        return true;

                    if (locs.depth(l) > 0 or locs.rootKind(l) != RootKind::Site or locs.siteKind(l) != SiteKind::Closure or
                        not closuresSeen.insert(l).second)
                        continue;

                    for (const auto& c : body.closures)
                    {
                        if (c.site != l)
                            continue;

                        for (const auto& capture : c.captures)
                        {
                            if (capture.outer == NoValue or holdsFresh(capture.outer))
                                return true;
                        }
                    }
                }

                return false;
            };

            for (auto v : made)
            {
                const Node& n = body.nodes[v];

                if (n.op != Op::Call and n.op != Op::Native)
                    continue;

                for (auto u : n.in)
                {
                    if (not fresh.empty() and not literals.count(u) and holdsFresh(u))
                        fresh.clear();
                }
            }

            std::vector<FieldWrite> out;

            for (auto v : made)
            {
                auto written = summary.callWrites.find(v);

                if (written == summary.callWrites.end())
                    continue;

                for (auto w : written->second)
                {
                    const LocId root = locs.rootOf(w);
                    const RootKind kind = locs.rootKind(w);

                    if (fresh.count(root) and ownField(w))
                        continue;

                    if (kind == RootKind::Unknown or kind == RootKind::Input or locs.depth(w) == 0)
                        return nullptr;

                    if (kind == RootKind::Param)
                    {
                        // A field of `this`, whose root's key is its index
                        if (locs.keyOf(root) == 0 and not body.thisClass.empty() and ownField(w))
                        {
                            out.push_back(FieldWrite{body.thisClass, fieldOf(w)});
                            continue;
                        }

                        return nullptr;
                    }

                    // Through a slot code not followed may have filled, or one nothing is seen in
                    if (locs.depth(w) > 1 and (heldInSlot(locs.parent(w)) & HeldAnything))
                        return nullptr;

                    std::set<std::string> classes;

                    for (auto o : objectsOf(w))
                    {
                        if (not classesOfObject(o, classes))
                            return nullptr;
                    }

                    const std::string field = fieldOf(w);

                    // An object of no class known (a native's, a component's proxy, say) may run listeners when
                    // written: any field
                    for (const auto& c : classes)
                        out.push_back(FieldWrite{c, c == "*" ? "*" : field});
                }
            }

            sortUnique(out);
            return std::make_shared<const std::vector<FieldWrite>>(std::move(out));
        }

        void ProgramEffects::markBody(const BodyIR& body, const Summary& summary)
        {
            // The nodes each call expression made: its calls, the object of a class called
            std::unordered_map<const void*, std::vector<ValueId>> madeBy;

            for (ValueId v = 0; v < body.nodes.size(); ++v)
            {
                const Node& n = body.nodes[v];

                if (n.origin and (n.op == Op::Call or n.op == Op::Native or n.op == Op::Literal))
                    madeBy[n.origin].push_back(v);
            }

            // A field called is no field read: a method, or a function a table holds, run with its receiver
            std::unordered_set<const Expression*> called;

            for (const auto& [e, v] : body.valueOf)
            {
                if (e->kind() == AstKind::CallExpression)
                    called.insert(static_cast<const CallExpression*>(e)->caller.get());
            }

            auto valueOf = [&body](const ExprPtr& e)
            {
                auto it = body.valueOf.find(e.get());
                return it == body.valueOf.end() ? NoValue : it->second;
            };

            auto join = [this](const ClassSet& a, const ClassSet& b) -> ClassSet
            {
                if (not a or not b)
                    return nullptr;

                std::set<std::string> both = *a;
                both.insert(b->begin(), b->end());
                return classSetOf(both);
            };

            for (const auto& [e, v] : body.valueOf)
            {
                Marks found;

                switch (e->kind())
                {
                    case AstKind::Get:
                    {
                        if (called.count(e))
                            continue;

                        const ValueId object = valueOf(static_cast<const Get*>(e)->object);

                        if (object == NoValue)
                            break;

                        const ObjectKinds kinds = kindsOf(body, object);

                        if (kinds.surelyInstance and not kinds.classes.empty())
                            found.instanceClasses = classSetOf(kinds.classes);

                        break;
                    }

                    case AstKind::IndexGet:
                        found.inRange = inRange(body, v);
                        break;

                    case AstKind::Set:
                    case AstKind::IndexSet:
                    {
                        const ExprPtr& target = e->kind() == AstKind::Set ? static_cast<const Set*>(e)->object : static_cast<const IndexSet*>(e)->object;
                        const ValueId object = valueOf(target);

                        if (object != NoValue)
                            found.targetClasses = targetClassesOf(body, object);

                        break;
                    }

                    case AstKind::CallExpression:
                    {
                        auto it = madeBy.find(e);
                        found.fieldWrites = fieldWritesOfMade(body, summary, it == madeBy.end() ? std::vector<ValueId>{} : it->second);
                        break;
                    }

                    default:
                        continue;
                }

                auto [at, added] = marks.of.try_emplace(e, found);

                if (added)
                    continue;

                // Of two bodies: what holds in both
                Marks& m = at->second;
                m.instanceClasses = join(m.instanceClasses, found.instanceClasses);
                m.inRange = m.inRange and found.inRange;
                m.targetClasses = join(m.targetClasses, found.targetClasses);

                if (not m.fieldWrites or not found.fieldWrites)
                    m.fieldWrites = nullptr;
                else
                {
                    std::vector<FieldWrite> both = *m.fieldWrites;
                    both.insert(both.end(), found.fieldWrites->begin(), found.fieldWrites->end());
                    sortUnique(both);
                    m.fieldWrites = std::make_shared<const std::vector<FieldWrite>>(std::move(both));
                }
            }
        }

        void ProgramEffects::findMarks()
        {
            if (marks.found)
                return;

            marks.found = true;

            if (not decisions.usable)
                return;

            auto mark = [this](const BodyIR& body)
            {
                if (const Summary* summary = summaryOfBody(body))
                    markBody(body, *summary);
            };

            for (const auto& [statement, body] : bodies.statementBodies)
                mark(body);

            for (const auto& [name, body] : bodies.followedBodies)
                mark(body);

            for (const auto& [name, body] : bodies.otherBodies)
                mark(body);

            // By file, its marks in the order of a walk: what a module compiled with them is told apart by
            marks.byFile.assign(bodies.programFiles.size(), "");

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                std::string text;
                size_t index = 0;

                auto classesText = [](const ClassSet& classes)
                {
                    std::string out = "{";

                    for (const auto& c : *classes)
                        out += c + ",";

                    return out + "}";
                };

                for (const auto& s : bodies.programFiles[f])
                {
                    eachExpr(s, [&](const ExprPtr& e) {
                        const Marks* m = marksOf(e.get());
                        const size_t i = index++;

                        if (not m)
                            return;

                        const std::string at = std::to_string(i);

                        if (m->instanceClasses)
                            text += at + "g" + classesText(m->instanceClasses);

                        if (m->inRange)
                            text += at + "r";

                        if (m->targetClasses)
                            text += at + "s" + classesText(m->targetClasses);

                        if (m->fieldWrites)
                        {
                            text += at + "c[";

                            for (const auto& w : *m->fieldWrites)
                                text += w.className + "." + w.field + ",";

                            text += "]";
                        }
                    }, true);
                }

                if (not text.empty())
                    marks.byFile[f] = "marks " + std::to_string(text.size()) + "." + std::to_string(std::hash<std::string>{}(text)) + ";";
            }
        }

        const ProgramEffects::Marks* ProgramEffects::marksOf(const Expression* e) const
        {
            auto it = marks.of.find(e);
            return it == marks.of.end() ? nullptr : &it->second;
        }

        std::vector<std::string> ProgramEffects::regionsOf(const std::string& global) const
        {
            auto it = heap.regions.find(global);
            return it == heap.regions.end() ? std::vector<std::string>{} : textsOf(locs, {it->second.begin(), it->second.end()});
        }

        std::string ProgramEffects::fileFacts(size_t f) const
        {
            std::string names;
            std::string told = decided(f) ? "" : "plain;";

            for (size_t i = 0; i < bodies.programFiles[f].size(); ++i)
            {
                const StatementPtr& s = bodies.programFiles[f][i];
                const std::string name = declaredBy(s);

                if (not name.empty())
                    names += name + ",";

                if (not decided(f))
                    continue;

                if (s->kind() == AstKind::VariableStatement and decisions.inferred.count(name))
                    told += "var " + name + ";";

                if (decisions.fileJoins[f][i].joined)
                    told += std::to_string(i) + " joins " + declaredBy(bodies.programFiles[f][decisions.fileJoins[f][i].target]) + ";";
            }

            if (names.empty())
                return "";

            const bool known = f < bodies.origins.size() and not bodies.origins[f].empty();
            return (known ? bodies.origins[f] : names) + ":" + (told.empty() ? "nothing;" : told);
        }

        std::string ProgramEffects::factsOf(const std::set<std::string>& identifiers) const
        {
            if (not decisions.usable)
                return "";

            std::vector<std::string> told;

            for (size_t f = 0; f < bodies.programFiles.size(); ++f)
            {
                // What the marks of its expressions are (findMarks): a module compiled with them is told apart by them
                const std::string marked = f < marks.byFile.size() ? marks.byFile[f] : "";

                // A file that declares nothing, marked, can only be told by its origin; the script itself is no module
                std::string line = decisions.decidedText[f];

                if (line.empty() and not marked.empty() and f > 0)
                    line = (f < bodies.origins.size() ? bodies.origins[f] : "") + ":";

                if (line.empty())
                    continue;

                const bool held = std::all_of(bodies.programFiles[f].begin(), bodies.programFiles[f].end(), [&](const StatementPtr& s)
                {
                    const std::string name = declaredBy(s);
                    return name.empty() or identifiers.count(name) > 0;
                });

                if (held)
                    told.push_back(line + marked);
            }

            std::sort(told.begin(), told.end());

            std::string out;

            for (const auto& text : told)
                out += text + "\n";

            return out;
        }

        int ProgramEffects::definitions(const std::string& name) const
        {
            auto it = defs.defined.find(name);
            return it == defs.defined.end() ? 0 : it->second;
        }
    }
}
