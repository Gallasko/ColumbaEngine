#pragma once

/**
 * @file ssa.h
 * @brief The SSA form of a body for the effect analysis: what each value is made of, what is written.
 *
 * A function's body or a top-level statement becomes a list of nodes, one per value made: the
 * parameters, the globals read, the constants, the tables made by a literal, the fields read, the
 * calls, and the phis where branches and loops join. Locals are not kept: a local is the node it
 * holds at each point. What the body does to the world is listed beside: the fields written
 * (`stores`), the globals assigned (`rebinds`), the values returned, and `unknown` when the body
 * holds what is not followed (a class below the top level, `this` outside a method, a dprint), with
 * what that may reach (`handed`, or `unknownAnything`).
 *
 * A closure (an anonymous function, a fun nested in a body) is a body of its own, built by
 * buildClosure and summed up as a function is; where it is made, its value is a Closure site, listed
 * in BodyIR::closures with what it captures. An outer local a closure assigns is unknown in the
 * outer body once the closure is made: a call of it may change the local at any time.
 *
 * A read `t[i]` in the body of `for (var i = 0; i < len(t); i++)` that assigns neither i nor t is marked
 * with that loop (Node::inRangeOf, BodyIR::countedLoops): it reads an entry t holds unless the loop changes
 * t's length, which only the program's writes say.
 *
 * A table made by a literal of the body is followed field by field while it is only read and
 * written with constant keys: a field read after a write is the value written. Any other use
 * (handed to a call, stored, returned, joined) and any loop entered end that for the rest of the
 * body; its field reads are then `Field` nodes.
 *
 * With the program's classes (ClassModel), a method is a function of its own, `this` its first
 * parameter: `Box(a)` is a new table handed to `Box.init`, and `x.m(a)` every method named `m`, there
 * being no other kind of method and no inheritance. ProgramEffects refuses a program where that is
 * not all a call can run.
 */

#include "locations.h"
#include "native_facts.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pg
{
    class Expression;
    class Statement;
    struct FunctionStatement;
    struct AnonymousFunction;
    struct TypeSpec;

    namespace ast
    {
        namespace analysis
        {
            using ValueId = uint32_t;

            constexpr ValueId NoValue = UINT32_MAX;

            enum class Op : uint8_t { Const, Param, Global, Literal, Field, Phi, Call, Native, Pure, Unknown };

            struct Node
            {
                Op op;
                std::vector<ValueId> in;        // Field: {base}; Phi/Call/Native/Pure: operands; Const/Param/Global/Literal: none
                KeyId key = Locations::AnyKey;  // Field: the key (AnyKey, a name, or a param key)
                LocId site = 0;                 // Literal: its site
                uint32_t param = 0;             // Param: its index
                // Global: the name; Call/Native: the callee ("" for a call of a value); Const: its text ("1", "\"a\"",
                // "none"); Literal: its site's text ("@0")
                std::string name;
                const void* origin = nullptr;   // The expression that made it

                // A call of a value that is no field (`g(a)`, g a local): the value called, its last operand.
                // NoValue for any other node, and for `x.m(a)`, whose receiver is its last operand
                ValueId callee = NoValue;

                // A read `t[i]` in the body of a counted loop over t (BodyIR::countedLoops): t, its base, and the
                // loop, its index there plus one. The read is of an entry t holds unless the loop changes t's
                // length, which only the whole program says (ProgramEffects::inRange). NoValue and 0 for any other
                ValueId inRangeOf = NoValue;
                uint32_t loopId = 0;
            };

            // A loop `for (var i = 0; i < len(t); i++)` of a body whose body reads `t[i]`, i and t never assigned in
            // it: the nodes and the stores made in it (its condition, body and increment), as ranges of ids
            struct CountedLoop
            {
                ValueId firstNode = 0;
                ValueId endNode = 0;
                size_t firstStore = 0;
                size_t endStore = 0;
            };

            // An outer local a closure reads or assigns, and what the outer body gives it: the join of every
            // value it is given anywhere in that body (a phi made at its end), not only where the closure is
            // made, since the closure may be called after any of them. A local a closure assigns has the
            // unknown among them too: a call of a closure may have changed it
            struct Capture
            {
                std::string name;
                ValueId outer;
            };

            // A closure a body makes, an anonymous function or a fun nested in the body: a body of its own,
            // summed up by the name of its site. Its own parameters come first, then its captures in order
            // (capture k is parameter `arity + k`)
            struct MadeClosure
            {
                LocId site;
                std::string name;                                // its site's text, what its summary goes by
                const AnonymousFunction* anonymous = nullptr;   // the one of the two it is
                const FunctionStatement* named = nullptr;
                uint32_t arity = 0;                              // its own parameters
                std::vector<Capture> captures;
            };

            // The text of a string constant (`"a"` -> `a`), nullopt for any other node: the one reader of
            // a constant's text, which keeps a string's quotes
            std::optional<std::string> stringConstKey(const Node& n);

            struct Store
            {
                ValueId base;
                KeyId key;  // AnyKey for push, insert and keys not known
                ValueId value;
            };

            struct BodyIR
            {
                std::vector<Node> nodes;
                std::vector<Store> stores;                               // base[key] = value, in program order
                std::vector<Store> entries;                              // A literal's constant and pure entries: held from its making, no write
                std::vector<std::pair<std::string, ValueId>> rebinds;    // a global assigned (name, value)
                std::vector<std::pair<std::string, ValueId>> defines;    // a top-level var or const (name, value)
                std::vector<ValueId> returns;
                bool endsWithoutReturn = false;                          // a function's end is reached: it returns none there
                // A function's, by parameter: its type specifier, nullptr for none and for `this`
                std::vector<std::shared_ptr<const TypeSpec>> paramTypes;
                std::string thisClass;                                   // a method's: the class of `this` (parameter 0); "" when not known
                std::vector<MadeClosure> closures;                       // the closures it makes, each its site once
                std::vector<CountedLoop> countedLoops;                   // by Node::loopId less one
                bool unknown = false;                                    // a class, `this` outside a method or a dprint inside
                // What code not followed may reach besides what a call hands it: what a dprint prints, and what a
                // local a closure assigns may hold (in the body that makes the closure, every value it is given there;
                // in the closure, every value it gives the local). Of a call of the closure, it may be any of them
                std::vector<ValueId> handed;
                bool unknownAnything = false;                            // `this` outside a method or a class inside: what it reaches is not known
                std::unordered_map<const Expression*, ValueId> valueOf;  // the IR mapped back to the AST
                std::unordered_map<KeyId, std::string> keyNames;         // the text of each key used, for dump()

                std::vector<ValueId> leaves(ValueId v) const;  // through phis, each non-phi once, in id order
                // `note`: a word for a node's origin (its type, say), written after its line when not empty
                std::string dump(const std::function<std::string(const void* origin)>& note = {}) const;
            };

            // The classes of a program, for the calls that run their methods
            struct ClassModel
            {
                std::set<std::string> classes;
                std::set<std::string> withInit;                          // Classes a call runs `init` of
                std::map<std::string, std::vector<std::string>> methods; // By name: the functions it may be

                // The name a method goes by among the functions
                static std::string functionOf(const std::string& className, const std::string& method) { return className + "." + method; }
            };

            // The program's top-level vars and consts with a type specifier, by name
            using TypedNames = std::map<std::string, std::shared_ptr<const TypeSpec>>;

            // `isNotDefined(name)`: true when the program defines nothing of that name (the builder still
            // checks locals). `natives`: what such a name does, by its specs.
            // `classes`: nullptr when a class is not to be followed. `typedGlobals`: an assignment to one
            // of them with a list or table type converts what it is given in place
            BodyIR buildFunction(const FunctionStatement& f, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                                 const NativeFacts& natives, const ClassModel* classes = nullptr, const TypedNames* typedGlobals = nullptr);
            // `className`: the class of the method, which `this` is an instance of ("" when not known)
            BodyIR buildMethod(const FunctionStatement& f, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                               const NativeFacts& natives, const ClassModel* classes, const TypedNames* typedGlobals = nullptr,
                               const std::string& className = "");
            BodyIR buildTopLevel(const std::shared_ptr<Statement>& s, Locations& locs, const std::function<bool(const std::string&)>& isNotDefined,
                                 const NativeFacts& natives, const ClassModel* classes = nullptr, const TypedNames* typedGlobals = nullptr);
            // A closure's body (BodyIR::closures): `captured` the names of its captures in order, parameters after its own
            BodyIR buildClosure(const AnonymousFunction& f, const std::vector<std::string>& captured, Locations& locs,
                                const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                                const ClassModel* classes, const TypedNames* typedGlobals = nullptr);
            BodyIR buildClosure(const FunctionStatement& f, const std::vector<std::string>& captured, Locations& locs,
                                const std::function<bool(const std::string&)>& isNotDefined, const NativeFacts& natives,
                                const ClassModel* classes, const TypedNames* typedGlobals = nullptr);
        }
    }
}
