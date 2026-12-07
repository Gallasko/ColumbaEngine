#pragma once

/**
 * @file summaries.h
 * @brief What a body does to the world, by access path: the evaluation of the SSA IR and the summary of each function.
 *
 * Each value of a body is given the locations it may name (its points-to set). From them come
 * the locations the body writes (a slot: `base[key] = v` writes `base.key`), the objects stored at
 * a location (edges), the globals it reads and rebinds, and what it returns. A function is summed
 * up once, its parameters as roots (`#0.[#1].*.amount`); a call of a function followed puts the
 * call's arguments in place of the parameters. A call of anything else is unknown: it may write
 * all that is reachable from what it is handed, written as `l.*`, and return any of it or a value
 * of its own (`in:@n`, an input made at that call). When that call runs code of the program (a
 * value called, a function not followed), it may also write anything (`?`) and return anything.
 *
 * A closure is summed up as a function is, by the name of its site, its captures parameters after its
 * own. A call of a value that may be a closure the body makes runs that closure's summary, its captures
 * bound to what the body gives them; a native that calls an argument (NativeFacts::callsArgument, sort's
 * comparator) runs it with what the native gives it. A closure of the body that may be called anywhere
 * else (handed to code not followed, stored, returned, captured) makes the body write `?`, as code not
 * followed does.
 *
 * `?` is not every object: code not followed reaches only what escaped to it (`escapes`), all reachable
 * from it, and the globals. What it is handed escapes, and so does what an escaping closure captures and
 * what a set joins with `?` (the set is `?` from then on, which must still stand for it).
 *
 * A value that is no object is `none` or `plain` (Locations::isValueOnly): a constant, arithmetic, a
 * native's number or string, and the none a field read may give (the field may be unset). They flow
 * as objects do, through phis, returns and stores, but have no field, are never written, and an edge
 * of one is kept apart (`valueEdges`): what the objects come to does not see them.
 *
 * A write is idempotent (`shape`) when every value it may store is the field's own old value or
 * a value made only of what is the same on every run: constants, and the arguments (`needsParams`)
 * and globals (`needsGlobals`) it names, provided those are invariant where the summary is used.
 */

#include "locations.h"
#include "ssa.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            constexpr size_t MaxLocsPerValue = 256;

            // A function of a cycle of calls whose summary has more writes and edges than this is wide. Each round
            // of the cycle can add paths one key deeper, under every key the bodies name: bounded, but past what a
            // compile can walk. A function out of a cycle is evaluated once and has no limit. The sizes measured
            // are in docs/superpowers/specs/2026-10-30-pgscript-ssa-effects-design.md, under Measured
            constexpr size_t MaxCycleSummaryEntries = 8192;

            // Of the values stored only, so it says nothing alone: nothing may be decided on it until both of
            // these are checked as well.
            // - What guards a store is not looked at: `if (t.on) { t.on = false } else { t.on = true }` stores
            //   constants and reads as idempotent, and it is not.
            // - Whether a store's key or index is invariant is not looked at. In `var i = t.n; t.y = l[i];
            //   t.n = i + 1` the write of `t.y` reads as idempotent, though each run reads the next entry. In
            //   `markAt(t.list, t.n); t.n = t.n + 1` with `fun markAt(l, i) { l[i].done = true }`, the write of
            //   `done` reads as idempotent, though each run marks the next entry
            struct Idempotence
            {
                bool shape = false;                  // every stored value is the field's own old value or invariant-made
                std::set<uint32_t> needsParams;      // ... provided these arguments are invariant at the call
                std::set<std::string> needsGlobals;  // ... and these globals are invariant in the program
            };

            struct Write
            {
                LocId at;  // the slot written
                Idempotence idempotence;
            };

            struct Edge
            {
                LocId at;     // a location
                LocId value;  // an object that may be stored there (param locations allowed in a summary), or a value only
            };

            struct Summary
            {
                uint32_t arity = 0;
                std::vector<LocId> returns;         // sorted, unique
                std::vector<Write> writes;          // one per location, sorted by location
                std::vector<Edge> edges;            // sorted, unique; of objects only
                std::vector<Edge> valueEdges;       // sorted, unique: a none or a plain value stored at a location
                std::set<std::string> reads;        // globals read and functions called, transitively through calls
                std::set<std::string> rebinds;      // globals assigned, transitively through calls
                bool unknown = false;               // calls what is not followed, or holds a closure
                bool wide = false;                  // grew past MaxCycleSummaryEntries: it writes and returns anything
                                                    // (`?`), a call of it is one not followed; reads and rebinds stay

                // What code not followed may reach, all that is reachable from it included: what is handed to it,
                // what an escaping closure captures, what was joined with the unknown (a set holding `?` and more, a
                // set past its guard). Sorted, unique, objects only and never `?`: the unknown is all of these.
                // `reachesAnything`: what it reaches is not known (`this` outside a method): nothing is contained
                std::vector<LocId> escapes;
                bool reachesAnything = false;

                // What each value of the body may be, by ValueId: the evaluation's points-to sets. Not in the digest
                std::vector<std::vector<LocId>> valueLocs;

                // By counted loop of the body (BodyIR::countedLoops): the locations written while it runs, by its
                // nodes and stores and by what the body writes as a whole (`?`). Sorted, unique. Not in the digest
                std::vector<std::vector<LocId>> countedLoopWrites;

                // By call node of the body (a Call, a Native): the locations it writes, what it runs included (a callee's
                // summary, a closure called, `?` for code not followed). Sorted, unique. Not in the digest
                std::map<ValueId, std::vector<LocId>> callWrites;

                // A text of the whole summary, the same from one compile to the next
                std::string digest(const Locations& locs) const;
            };

            class Evaluator
            {
            public:
                // `followed(name)`: a program function defined once, never rebound; its summary is in `summaries`.
                // `defined(name)`: the program defines that name, as a function, a class or a global (a global
                // may hold a function); a name it does not define is an engine native
                // `natives` outlives the evaluator
                Evaluator(Locations& locs, const std::map<std::string, Summary>& summaries,
                          std::function<bool(const std::string&)> followed, std::function<bool(const std::string&)> defined,
                          const NativeFacts& natives);

                Summary evaluate(const BodyIR& body);
                size_t collapsed() const;  // values that hit MaxLocsPerValue

            private:
                Locations& locs;
                const std::map<std::string, Summary>& summaries;
                std::function<bool(const std::string&)> followed;
                std::function<bool(const std::string&)> defined;
                const NativeFacts& natives;
                size_t collapsedCount = 0;
            };

            // Every followed function summed up: reverse topological order of the call graph, a fixpoint inside each cycle
            std::map<std::string, Summary> summarize(const std::map<std::string, BodyIR>& bodies, Locations& locs,
                                                     const std::function<bool(const std::string&)>& followed,
                                                     const std::function<bool(const std::string&)>& defined, const NativeFacts& natives,
                                                     size_t& collapsed);
        }
    }
}
