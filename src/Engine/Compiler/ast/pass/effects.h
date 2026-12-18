#pragma once

/**
 * @file effects.h
 * @brief Whole-program read/write effects analysis, for passes that need to know whether a value can
 *        change.
 *
 * Built on the SSA form of each function body (analysis/ssa.h) and on per-function summaries keyed
 * by access path (analysis/summaries.h). A location is an access path naming a slot: `base[key] = v`
 * writes the location `base.key`, and `l.*` stands for everything reachable from l.
 *
 * - An edge records what a location may point to. The program's edges come from its top-level
 *   statements and from each function body taken on its own, since the host may call any function
 *   by name; for such a call, only the edges that do not depend on a parameter are used.
 * - Edges are resolved to abstract objects: an allocation site (a table created by a literal), a
 *   global, or an unknown value. A path is resolved through what its prefix points to, so an edge
 *   applies to every object its location may resolve to (`t.b.x` is also `u.x` once `t.b` may point
 *   to `u`). A path that resolves to no object (a field of a number, or a field of a table that was
 *   never assigned a table) is not followed further.
 * - A table stored in exactly one place is named after that place, and all elements of a list share
 *   one key: the 200 rows of a table are the single object `g:rows.*`. Containers are not analyzed
 *   element by element. An object still named by its allocation site is stored in several places,
 *   or in none.
 * - Writing a slot does not count as writing the object it points to, unless the location stands for
 *   everything reachable (as left by a call the analysis does not follow); then the write covers
 *   everything reachable from it, transitively.
 * - A global's region is the set of objects it may reach. A write affects a global when it writes
 *   into one of those objects.
 * - A global the program never defines is an input: its value is unknown and may differ between
 *   runs. `?` stands for any escaped object (`heap.escaped`): anything a global may reach, anything
 *   passed to code the analysis does not follow or stored into `?`, the inputs, and everything
 *   reachable from these. Unfollowed code is assumed to reach nothing else, so a table held only by
 *   the program's own code keeps the values it was given. A value stored into `?` may end up in any
 *   escaped object.
 * - `none` and plain (non-object) values are not objects. Their edges are kept separately
 *   (Summary::valueEdges), so they never appear in the heap, the regions, or the write sets.
 * - Each allocation site records what created it (analysis::SiteKind) and, for an instance, which
 *   class was called. It keeps that identity when it is named after the single place it is stored
 *   (`g:points.*`). kindsOf returns, through the heap, what created each object a value may point to
 *   and whether the value may be none; the none and plain values assigned to a slot are considered
 *   alongside its objects.
 * - The per-expression results (findMarks) are what ProgramConstsPass attaches to the AST as marks:
 *   the classes of the object a field read reads from or a field write writes to, whether an element
 *   read is in range, and the fields of instances a call may write. Marks name classes, not objects:
 *   a write marked as into Point objects writes neither into a table created by a literal nor into an
 *   instance of another class.
 *
 * The effects of a top-level statement (StatementEffects) include those of every call it makes,
 * transitively, since the whole program runs from its top-level statements.
 *
 * A `constexpr` is proved from these results: everything it is built from, consts included, must be
 * the same on every run, and every statement that may write into what it reaches becomes part of its
 * initialization. A `const` is trusted as declared; a `constexpr` is checked: ProgramConstsPass
 * rejects the program with the errors constexprProblems reports.
 */

#include "program_view.h"
#include "run_once.h"

#include "Compiler/ast/analysis/summaries.h"
#include "Interpreter/statement.h"

#include <cassert>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pg
{
    namespace ast
    {
        // What one top-level statement does
        struct StatementEffects
        {
            std::set<std::string> reads;
            std::vector<analysis::LocId> writes;
            std::set<std::string> rebinds;
            bool unknown = false;
        };

        // Objects are few and looked through far more often than added to: a sorted list of them, what
        // the sets of every field of every table cost in nodes otherwise
        class ObjectSet
        {
        public:
            ObjectSet() = default;

            // `objects` in any order, repeats included
            explicit ObjectSet(std::vector<analysis::LocId> objects);
            ObjectSet(std::initializer_list<analysis::LocId> objects) : ObjectSet(std::vector<analysis::LocId>(objects)) {}

            auto begin() const { return items.begin(); }
            auto end() const { return items.end(); }
            size_t size() const { return items.size(); }
            bool operator<(const ObjectSet& other) const { return items < other.items; }
            bool empty() const { return items.empty(); }

            size_t count(analysis::LocId object) const;

            bool insert(analysis::LocId object);        // True when it was not in
            bool insert(const ObjectSet& objects);      // True when one was not in

        private:
            std::vector<analysis::LocId> items;
        };

        // Why a constexpr of the program is not proved
        struct ConstexprProblem
        {
            std::string name;
            std::string message;  // Whole: where, what, why
        };

        class ProgramEffects
        {
        public:
            // The program: its files' top-level statements, the script's first, and what each imports
            // where (`imports`: what is not imported runs after, in order), and what tells each file
            // from any other (`origins`, ProgramFiles: factsOf says it). False when code of the
            // program runs behind what the bodies show (a metamethod, a function a field of a table may
            // hold where a method is called) or a `return` in a top-level statement decides whether
            // what follows runs at all: then nothing it says may be used. `natives`: what a name the
            // program does not define does, kept for the questions after
            bool analyze(const std::vector<std::vector<StatementPtr>>& files, const FileImports& imports, const std::vector<std::string>& origins,
                         const analysis::NativeFacts& natives);

            // A top-level statement of the program; any other is unknown: it may do anything, and
            // onlyMakes refuses it
            StatementEffects effectsOf(const StatementPtr& statement) const;

            // The file of the program a module's own parse is (the same source): the one with the same
            // statements, by kind and name, at every index. NoFile when none is; TwinFiles when two could
            // be: nothing was decided for those
            static constexpr int NoFile = -1;
            static constexpr int TwinFiles = -2;

            // What a statement among open consts answers when it joins none of them
            static constexpr int NoJoin = -1;

            int fileOf(const std::vector<StatementPtr>& statements) const;

            // A name whose value is the same on every run: a const all of whose writers join it, a
            // function defined once and never rebound, a known native, or a var found to be a const
            // (inferredConsts)
            bool invariant(const std::string& name) const;

            // Whether a statement only makes what these globals hold: it reads only what is the same
            // on every run (a var in the making counts, a const must be one that does), calls nothing
            // unknown, rebinds nothing, and writes only into what they reach or what it made itself
            // (reached by no global)
            bool onlyMakes(const StatementEffects& effects, const std::set<std::string>& targets) const;

            // The constexprs of the program that could not be proved, in the order they are declared
            const std::vector<ConstexprProblem>& constexprProblems() const { return decisions.problems; }

            // Why `analyze` gave up, "" when it did not
            const std::string& refusal() const { return decisions.refused; }

            // The top-level vars the program defines once and never changes, made of what is the
            // same on every run: as good as consts
            const std::set<std::string>& inferredConsts() const { return decisions.inferred; }

            // What the program decided for a file: one Join per statement of it (ast::walkConsts, the
            // parser's empty statements left aside). Nothing joins in a file another could be taken for,
            // and only constant fills in a file that runs more than once (a module imported twice, or
            // imported by one)
            const std::vector<Join>& joinsInFile(size_t file) const { return decisions.fileJoins[file]; }

            // Whether anything was decided for a file: nothing is for one another file of the program
            // could be taken for (its joins are all empty), the plain walk is what it gets
            bool decided(size_t file) const { return decisions.undecidedFiles.count(file) == 0; }

            // Every write of the statement stores what it stored last run, by the values stored only
            // (analysis::Idempotence says what that leaves unchecked: nothing is decided on it)
            bool idempotent(const StatementPtr& statement) const;

            // A function followed; nullptr for any other name
            const analysis::Summary* summaryOf(const std::string& function) const;

            // The IR the analysis read, for a pass to build on: BodyIR::valueOf maps an expression of the
            // body to its value. Of a function (nullptr for any other name, and for one defined more than
            // once: which of them a call runs is not known); of a top-level statement of the program but
            // a function or an import (nullptr for any other)
            const analysis::BodyIR* bodyOf(const std::string& function) const;
            const analysis::BodyIR* bodyOf(const StatementPtr& statement) const;

            // The locations a statement writes, as written and as slots of the objects they name, as
            // sorted texts
            std::vector<std::string> writtenTexts(const StatementPtr& statement) const;

            // The texts of what a value of a top-level statement or function may be, sorted ("none", "plain",
            // "@3", "g:t.*"), as the evaluator found them (locations, not resolved objects). Empty for a body
            // the analysis did not evaluate
            std::vector<std::string> valueTexts(const analysis::BodyIR& body, analysis::ValueId v) const;

            // What a global may reach, as sorted texts
            std::vector<std::string> regionsOf(const std::string& global) const;

            // What made the objects a value may be
            struct ObjectKinds
            {
                // Every object an Instance or a Table site: no none, no plain, no `?`, no input, no parameter not known
                bool surelyInstance = false;
                std::set<std::string> classes;  // the classes of the Instance sites; a Table site adds "{}"
                // false when none is shown not to be among what it may be. Told, not relied on (the marks take
                // surelyInstance alone): a native's fresh value that is no table is taken as plain, though the
                // native may give none
                bool mayBeNone = true;
            };

            // What a value of a top-level statement or function may be, resolved through the heap: the objects
            // its locations name and the values stored where they point. A parameter is not known, unless it is
            // `this` (an instance of its method's class) or has a type specifier (never none unless `T?`; a
            // table, "{}", for `{T}`). Nothing surely for a body the analysis did not evaluate
            ObjectKinds kindsOf(const analysis::BodyIR& body, analysis::ValueId v) const;

            // A read `t[i]` of a counted loop (analysis::Node::inRangeOf) reads an entry t holds: t is only lists of
            // the program, and nothing the loop writes is a slot of one, `?` included when one escaped. kindsOf
            // then leaves out the none of an absent entry. False for any other value
            bool inRange(const analysis::BodyIR& body, analysis::ValueId v) const;

            // What a write into a value of a top-level statement or function writes into: the classes of the objects
            // it may be, a table or a list made by a literal "{}" (ObjectKinds::classes). nullptr when that is not
            // known: `?`, an input, a parameter but `this` (an instance of its method's class), a native's table,
            // a slot code not followed may have filled, a global's own value no site goes by, a slot no object is
            // seen in, a value that names nothing. A value that is only none or plain gives the empty set: the write
            // stops the script, and writes into nothing
            ClassSet targetClassesOf(const analysis::BodyIR& body, analysis::ValueId object) const;

            // The fields of the instances a call of a body (an expression BodyIR::valueOf holds) may write, what it
            // runs included, as (class, field): field "*" for a key not known, class "*" for a native's table.
            // nullptr when it may write anything: through `?`, an input or a parameter (but a field of `this`), or
            // an object targetClassesOf would not know. The fields of the object a class called makes are left out:
            // nothing held it before the call
            FieldWrites fieldWritesOf(const analysis::BodyIR& body, const Expression* call) const;

            // What the analysis found of an expression, for ProgramConstsPass to mark on it (the fields of the same
            // names on Get, IndexGet, Set, IndexSet and CallExpression)
            struct Marks
            {
                ClassSet instanceClasses;  // Get: kindsOf its object, when surely an instance
                bool inRange = false;      // IndexGet: inRange
                ClassSet targetClasses;    // Set, IndexSet: targetClassesOf its object
                FieldWrites fieldWrites;   // CallExpression: fieldWritesOf
            };

            // The marks of the expressions of every body the analysis evaluated, closures included, found once: an
            // expression of two bodies gets what holds in both. From then on factsOf tells them too. Nothing when
            // the analysis is not usable
            void findMarks();

            // The marks of an expression of the program's files, nullptr when nothing is known of it
            const Marks* marksOf(const Expression* e) const;

            // A file of the program as the analysis read it, the parser's empty statements included
            const std::vector<StatementPtr>& statementsOf(size_t file) const { return bodies.programFiles[file]; }

            // Values that hit their guard, now the unknown: sound, reported only
            size_t collapsed() const { return decisions.collapsedValues; }

            // What was decided for the files a module may be made of, as text (a module cache's key):
            // those whose every name it holds (`identifiers`, its own and its imports'), one line a
            // file, by its origin, a file with nothing decided included: a file of the same names is
            // not that file. A module comes out of the pass by what was decided for it alone: why does
            // not matter, every program decides anew
            std::string factsOf(const std::set<std::string>& identifiers) const;

            int definitions(const std::string& name) const;

        private:
            // What the program defines at its top level
            struct Definitions
            {
                std::map<std::string, int> defined;  // Top-level definitions by name (var, const, fun, class)
                std::set<std::string> consts;
                std::set<std::string> constexprs;
                std::vector<std::string> constexprOrder;
                std::set<std::string> vars;
                std::set<std::string> rebinds;       // Globals assigned besides their definition
                std::map<std::string, const Statement*> definitionOf;  // A top-level var's statement

                std::set<std::string> invariantConsts;  // The consts all of whose writers join them
                std::unordered_set<analysis::LocId> definedRoots;
            };

            // The program as it was read: its files and the order they run in, the IR of every body and
            // what each sums up to
            struct Bodies
            {
                std::vector<std::vector<StatementPtr>> programFiles;  // What the sites and `topLevel` are keyed by, kept alive
                std::vector<bool> runTwice;                           // By file: runs more than once in a run of the program

                // The order the program runs in, an import where it stands
                std::unordered_map<const Statement*, size_t> ranAt;
                std::unordered_map<std::string, size_t> definedAt;    // The last definition of a name
                std::vector<std::string> origins;                     // By file, what the program was given

                std::set<std::string> followed;      // The functions summed up
                std::set<std::string> closures;      // The closures summed up, by their sites' names: in followedBodies
                std::vector<std::pair<std::string, analysis::BodyIR>> closureBodies;  // Until chooseFollowed takes them
                std::map<std::string, analysis::BodyIR> followedBodies;
                std::vector<std::pair<std::string, analysis::BodyIR>> otherBodies;         // Of the functions not followed
                std::vector<analysis::Summary> otherSummaries;                              // By index in otherBodies
                std::vector<std::pair<const Statement*, analysis::BodyIR>> statementBodies;
                std::unordered_map<const Statement*, size_t> statementBodyAt;              // Where in statementBodies
                std::map<std::string, analysis::Summary> summaries;
                std::unordered_map<const Statement*, analysis::Summary> topLevel;
            };

            // What the edges come to. Each object is named by a location: a root, or a path of holders
            struct Heap
            {
                // Object -> field -> objects it may hold
                std::unordered_map<analysis::LocId, std::unordered_map<analysis::KeyId, ObjectSet>> fields;
                std::unordered_map<analysis::LocId, ObjectSet> successors;  // Object -> what any of its fields may hold
                std::unordered_map<analysis::LocId, ObjectSet> holds;  // Global -> objects it may hold
                std::unordered_map<analysis::LocId, analysis::LocId> holderOf;  // A site stored in one place: that place
                std::unordered_map<analysis::LocId, std::vector<analysis::LocId>> sitesNamed;  // An object sites go by (holderOf): those sites
                ObjectSet anywhere;                                    // Stored in `?`: any field may hold them
                std::unordered_set<analysis::LocId> reachingAll;       // Locations that stand for all that is reachable

                std::map<std::string, ObjectSet> regions;              // Global -> objects it may reach
                std::unordered_map<analysis::LocId, std::set<std::string>> reachedBy;

                // What code not followed may reach, `?` among them: a `?` write writes each, a `?` value may be
                // any. `escapedAll`: what it reaches is not known (Summary::reachesAnything), every object
                ObjectSet escaped;
                bool escapedAll = false;

                // Once `escaped` is known: what is stored in `?` is in a field of an escaped object only. While the
                // heap is made, it is in every field, so a slot given what such a field holds has it in its own
                bool anywhereContained = false;
            };

            // What the analysis settled, and why it gave up when it did
            struct Decisions
            {
                bool usable = false;

                std::vector<std::vector<Join>> fileJoins;  // By file, by statement
                std::set<size_t> undecidedFiles;           // Files another could be taken for
                std::vector<std::string> decidedText;      // By file: fileFacts

                std::set<std::string> inferred;
                size_t collapsedValues = 0;

                std::vector<ConstexprProblem> problems;
                std::string refused;
            };

            // The facts marked on the AST (findMarks)
            struct FoundMarks
            {
                bool found = false;
                std::unordered_map<const Expression*, Marks> of;
                std::vector<std::string> byFile;  // By file: what factsOf tells of its marks, "" for none
            };

            // What a slot may hold besides objects, the heap whole: made by the first kindsOf. Bits of
            // HeldNone, HeldPlain, HeldAnything
            static constexpr uint8_t HeldNone = 1, HeldPlain = 2, HeldAnything = 4;

            struct HeldValues
            {
                bool made = false;
                std::unordered_map<analysis::LocId, uint8_t> own;  // A global or an input: what it is given itself
                std::unordered_map<analysis::LocId, std::unordered_map<analysis::KeyId, uint8_t>> fields;  // Object -> field -> what it may hold
                std::unordered_map<analysis::LocId, uint8_t> anyField;  // Object -> what any of its fields may hold (all of fields[o])
                uint8_t anywhere = 0;  // Stored in `?`: any field of an object that escaped may hold it
                // Code not followed writes `?` (or a summary is wide): what escaped may hold anything, and a
                // global be given anything; when it reaches anything (heap.escapedAll), no value is proved
                bool tainted = false;
            };

            // Made where first needed, questions included, and only ever read back
            struct Caches
            {
                std::unordered_map<const analysis::BodyIR*, const analysis::Summary*> summaryOfBody;  // Every body evaluated, once asked
                HeldValues held;
                std::unordered_map<analysis::LocId, ObjectSet> objectsMemo;
                std::unordered_map<analysis::LocId, ObjectSet> reachableMemo;
                std::map<ObjectSet, ObjectSet> reachableOfSet;                              // Many locations hold the same objects
                std::map<std::pair<ObjectSet, analysis::KeyId>, ObjectSet> fieldOfSet;      // And are the same field of them
                std::unordered_map<analysis::LocId, analysis::LocId> namedObjects;
                std::map<std::pair<const analysis::BodyIR*, analysis::ValueId>, bool> inRange;  // By read marked in range
                std::map<std::set<std::string>, ClassSet> classSets;  // Each set of classes marked once
                analysis::Summary anything;  // What a statement not of the program does, once asked
                std::vector<uint32_t> addedAt;  // By location: the last round that added it
                uint32_t addRound = 0;
                bool roundOpen = false;  // Set and checked in debug builds only

                // A round of adding objects: each location is added once in it (`addedNow`). Rounds
                // do not nest: a second one would forget what the first added
                class Round
                {
                public:
                    explicit Round(Caches& caches) : caches(caches)
                    {
#ifndef NDEBUG
                        assert(not caches.roundOpen);
                        caches.roundOpen = true;
#endif
                        ++caches.addRound;
                    }

                    ~Round()
                    {
#ifndef NDEBUG
                        caches.roundOpen = false;
#endif
                    }

                    Round(const Round&) = delete;
                    Round& operator=(const Round&) = delete;

                private:
                    Caches& caches;
                };
            };

            Definitions defs;
            Bodies bodies;
            Heap heap;
            Decisions decisions;
            FoundMarks marks;

            // What the natives do, by their specs: a copy, the questions come after analyze returns
            analysis::NativeFacts natives{nullptr};

            // The locations every LocId and KeyId indexes into: made all through analyze, and by the
            // questions after it
            mutable analysis::Locations locs;

            mutable Caches caches;

            // The summary of a body; the values of it that hit their guard are added to the count of the
            // decisions
            analysis::Summary evaluate(const analysis::BodyIR& body);

            // What a statement does: from the analysis when it is of the program, else read now
            const analysis::Summary& summaryOfStatement(const StatementPtr& statement) const;
            StatementEffects effectsFrom(const analysis::Summary& summary) const;

            bool isInput(analysis::LocId l) const;

            // Code not followed may reach the object: it escaped, is an input or `?`
            bool escapedObject(analysis::LocId object) const;

            // An object the program did not make: an input, `?`, a native's (a component's proxy, say), a global's
            // own value. A write into one may run its setter, which may send an event handled at once: listeners
            // of the program run, and write what they reach
            bool madeOutside(analysis::LocId object) const;

            // Whether a field or index write of the program may be into an object it did not make (madeOutside),
            // or into a parameter, which may be one. As a `?` write does, it may change what escaped
            bool writesIntoOutside() const;

            // Whether what an instance of the class holds at l (a path below `this`) may be made outside the program
            bool heldBelow(const std::string& className, analysis::LocId l) const;

            // True for any name the program does not define (`defined`): an engine native, which sees only
            // what it is handed, or a name no code defines
            bool isNotDefined(const std::string& name) const { return defs.defined.count(name) == 0; }

            // The holder of each site stored in one place only (`heap.holderOf`), and the sites each
            // object a site goes by names (`heap.sitesNamed`)
            void findHolders(const std::vector<analysis::Edge>& edges);
            analysis::LocId objectNamed(analysis::LocId site) const;

            bool reachesAll(analysis::LocId l) const;

            // False when the location was added already this round: a field of many entries holds the
            // same few objects, each is only added once
            bool addedNow(analysis::LocId object) const
            {
                if (object >= caches.addedAt.size())
                    growAdded(object);

                if (caches.addedAt[object] == caches.addRound)
                    return false;

                caches.addedAt[object] = caches.addRound;
                return true;
            }

            void growAdded(analysis::LocId object) const;

            void addFieldsOf(analysis::LocId object, analysis::KeyId key, std::vector<analysis::LocId>& out) const;
            ObjectSet reachableFrom(const ObjectSet& objects) const;

            // The objects a location may hold
            const ObjectSet& objectsAt(analysis::LocId l) const;

            // The summary of a body of the program the analysis evaluated, nullptr for any other
            const analysis::Summary* summaryOfBody(const analysis::BodyIR& body) const;

            // inRange of a read marked, its summary found: worked out once (caches.inRange)
            bool entryInRange(const analysis::Summary& summary, const analysis::Node& read) const;

            // Code not followed reaches what is not known, and may have stored anything: no value is proved
            bool blind() const;

            // The classes an object may be of, added to `into` (a native's table adds "*"): false when that is not
            // known (`?`, an input, a global code not followed may have given anything, no site it goes by)
            bool classesOfObject(analysis::LocId object, std::set<std::string>& into) const;

            // A set of classes, shared by every mark of the same
            ClassSet classSetOf(const std::set<std::string>& classes) const;

            // What the nodes a call expression made write (fieldWritesOf): its calls, and the new object of a class
            // called, whose own fields it leaves out
            FieldWrites fieldWritesOfMade(const analysis::BodyIR& body, const analysis::Summary& summary,
                                          const std::vector<analysis::ValueId>& made) const;

            // The marks of every expression a body evaluated (`marks.of`)
            void markBody(const analysis::BodyIR& body, const analysis::Summary& summary);

            // What none and plain values reach (`caches.held`): every value edge held at the objects its
            // location names, then what a slot copies from another, until nothing is added
            void findHeldValues() const;

            // The slots a hold added to: fields by object and key, and `?`
            struct GrownSlots
            {
                std::vector<std::pair<analysis::LocId, analysis::KeyId>> fields;
                bool anywhere = false;
            };

            // Held at every object `at` may name, as spread does an edge. True when something was added;
            // what was is told in `grown` when given
            bool hold(analysis::LocId at, uint8_t bits, GrownSlots* grown = nullptr) const;

            // Held in a field of an object: what the heap whole says, `anyField` kept with it
            bool holdField(analysis::LocId object, analysis::KeyId key, uint8_t bits) const;

            // What the slot a location names may hold besides objects (a location below a root)
            uint8_t heldInSlot(analysis::LocId l) const;

            // All that is reachable from what a location may hold
            const ObjectSet& reachableAt(analysis::LocId l) const;

            // The objects a write writes into, and those of every write. A write of `?` writes all that escaped
            ObjectSet objectsOf(analysis::LocId write) const;
            ObjectSet written(const std::vector<analysis::LocId>& writes) const;

            // What collectDefinitions reads off the top levels besides `defs`: the functions and the
            // classes, and what refuses the program before a body is built
            struct TopLevels
            {
                std::map<std::string, int> functions;  // Methods included: how many times each is defined
                analysis::ClassModel classes;
                bool hiddenCode = false;               // A metamethod is named
                bool classBelow = false;               // A class is defined below the top level
                bool returnsEarly = false;             // A top-level statement holds a return
            };

            // Who writes what, each with the edges it adds: the top-level statements first, then every
            // function
            struct Writers
            {
                std::vector<std::vector<analysis::LocId>> ownWrites;    // By writer
                std::vector<std::string> names;                         // By writer: what to call it
                std::unordered_map<const Statement*, size_t> writerOf;  // A statement's writer
                std::vector<analysis::Edge> edges;
                std::vector<analysis::LocId> escapes;                   // What code not followed may reach (Summary::escapes)
                bool reachesAnything = false;                           // Code not followed of a writer reaches what is not known
                size_t statements = 0;                                  // How many writers are statements
                std::vector<std::set<analysis::LocId>> inOwnTables;     // By function: the writes that stay in what it made
            };

            // Gives the analysis up for `why`: nothing it found may be used. False, what analyze returns then
            bool refuse(std::string why);

            // The phases of analyze, in the order it runs them. A wrong fact comes from one of them: each
            // one's output can be looked at before the next runs

            // The files' statements, what the top levels define (`defs`), and what `found` says of them
            void collectDefinitions(const std::vector<std::vector<StatementPtr>>& files, TopLevels& found);

            // Why the program is refused before a body is built, "" when it is not: code runs behind what
            // the bodies show, a class runs what they do not, or a top-level return decides what runs
            std::string refusalBeforeBodies(const TopLevels& found) const;

            // Where each statement runs (`bodies.ranAt`, `bodies.definedAt`), and the files that run more
            // than once (`bodies.runTwice`)
            void findRunOrder(const FileImports& imports);

            // The program's typed top-level vars: an assignment to one converts what it is given
            analysis::TypedNames typedGlobals() const;

            // The IR of every function, method and top-level statement but an import, and the globals they
            // assign (`defs.rebinds`). The functions' and methods' go to `functionBodies`, the closures'
            // (anonymous functions and funs nested in a body, closures' own included) to `bodies.closureBodies`
            void buildBodies(const analysis::ClassModel& classes, const analysis::TypedNames& typed,
                             std::vector<std::pair<std::string, analysis::BodyIR>>& functionBodies);

            // A name that may hold something else is no class a call can tell: refuses the program when it
            // assigns one of its classes. True when it did
            bool refuseReboundClasses(const analysis::ClassModel& classes);

            // The functions followed: defined once, as a function, and never assigned, so what a call of
            // one runs is known. Their bodies go to `bodies.followedBodies`, the others' to `bodies.otherBodies`.
            // Every closure is followed where it is made: its body goes to `bodies.followedBodies` too
            // (a call of it is by its site, BodyIR::closures)
            void chooseFollowed(const std::map<std::string, int>& functions,
                                std::vector<std::pair<std::string, analysis::BodyIR>>& functionBodies);

            // The summary of every function followed (`bodies.summaries`), callees before their callers
            void summarize();

            // The summary of every top-level statement (`bodies.topLevel`), a writer each
            void evaluateStatements(Writers& writers);

            // Every function as a writer: a host may call one by name, or a statement read as anything may.
            // What it does to its parameters is left out, it is only known at a call. A closure is none: what
            // it does is where it is called, and one that may be called elsewhere has its maker write `?`
            void evaluateFunctions(Writers& writers);

            // The heap: each edge held at every object its location may name
            void resolveEdges(const std::vector<analysis::Edge>& edges);

            // The edges of a location, an edge group: a location has thousands of them
            struct EdgesAt
            {
                analysis::LocId at;
                bool all;                           // It stands for all that is reachable
                std::vector<analysis::LocId> values;
                size_t read;                        // How much it read when last made: what it reads only grows
            };

            // One edge group added to every object its location names, from what the heap holds now. Read
            // the same as when it was last made, it has nothing to add. True when the heap grew
            bool spread(EdgesAt& group);

            // What each global may reach (`heap.regions`, `heap.reachedBy`)
            void findRegions();

            // What code not followed may reach (`heap.escaped`): the regions, `?` and what is stored in it, the
            // inputs, what the writers hand to such code (`escapes`), all reachable from those
            void findEscaped(const std::vector<analysis::LocId>& escapes, bool anything);

            // A slot of a table a call makes is written in that table, no table of the program: stored in
            // one, that is the store's write. A function's writes into what it made itself are dropped. Only a
            // site's own slots (depth 1) are known to be its own: anything deeper may be below what that table
            // holds, unless all it holds on the way was made by the call too
            void dropWritesInOwnTables(Writers& writers) const;

            // `writers`: the objects each statement or function writes into, `writerNames` what to call
            // them. The vars found to be consts and the consts found not to be rest on each other: both
            // found again until none is lost. checkConstexprs runs last, on who writes what it found
            void settleConsts(const std::vector<ObjectSet>& writers, const std::unordered_map<const Statement*, size_t>& writerOf,
                              const std::vector<std::string>& writerNames);

            // Files that cannot be told apart (`decisions.undecidedFiles`): a module of them could not be
            // given what was decided
            void findUndecidedFiles();

            // Why each constexpr is not proved (`decisions.problems`), in the order they are declared.
            // `writersReaching`: all that may write what a global reaches; `makesOrCameBefore`: whether a
            // writer is part of making a const, or of one made before it (settleConsts says both)
            void checkConstexprs(const std::function<std::set<size_t>(const std::string&)>& writersReaching,
                                 const std::function<bool(size_t, const std::string&)>& makesOrCameBefore,
                                 const std::unordered_map<const Statement*, size_t>& writerOf, const std::vector<std::string>& writerNames);

            // The walk of a file with what the program knows now
            std::vector<Join> walkFile(size_t file) const;

            // A statement standing among open consts that is part of making them: the const it joins,
            // NoJoin when it joins none
            int joinTarget(const std::vector<StatementPtr>& file, size_t statement, const std::vector<size_t>& open) const;

            // What was decided for a file, by its origin (what it declares, with none); "" when it
            // declares nothing: nothing can be decided for it
            std::string fileFacts(size_t file) const;

            // Whether a write of a function goes only through tables the function made, by what it stores
            // (`edges`, its own): each step of the path holds nothing else, so it writes what this call
            // made and nothing that was there before it
            bool staysInOwnTables(analysis::LocId write, const std::vector<analysis::Edge>& edges) const;

            // "path:line" of a statement of the program
            std::string placeOf(const Statement* statement, unsigned line) const;

            // The first name a const or a var was made of that is not the same on every run, "" when
            // none is, all the way down: a const's word is not taken. `making`: its statements, by name
            std::string madeOfChange(const std::string& name, const std::map<std::string, std::vector<StatementPtr>>& making,
                                     std::set<std::string>& seen) const;
        };
    }
}
