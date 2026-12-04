#include "native_spec_check.h"

#include "Compiler/ast/analysis/native_facts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <utility>

namespace pg
{
    namespace test
    {
        namespace
        {
            using ast::analysis::NativeShape;
            using ast::analysis::Type;
            using ast::analysis::parseSpec;

            // A type variable bound for one argument set: what its arguments were made of
            using Bindings = std::map<std::string, Type>;

            constexpr size_t setsPerSpec = 20;
            constexpr size_t largestContainer = 8;

            // A container's entries as they stood
            struct Shallow
            {
                bool list = false;
                std::vector<Value> entries;                          // A list's
                std::vector<std::pair<int64_t, Value>> ints;         // A table's int keys, ascending
                std::vector<std::pair<std::string, Value>> fields;   // A table's fields, in slot order

                std::vector<Value> values() const
                {
                    if (list)
                        return entries;

                    std::vector<Value> out;

                    for (const auto& [key, value] : ints)
                        out.push_back(value);

                    for (const auto& [name, value] : fields)
                        out.push_back(value);

                    return out;
                }
            };

            bool isContainer(Value v) { return IS_VECTOR(v) or IS_INSTANCE(v); }

            bool isCallable(Value v) { return IS_CLOSURE(v) or IS_NAT_FUNC(v) or IS_BOUND_METHOD(v); }

            Shallow shallowOf(VM& vm, Value v)
            {
                Shallow out;

                if (IS_VECTOR(v))
                {
                    out.list = true;
                    out.entries = vm.asVector(v)->fields;
                    return out;
                }

                ObjInstance* table = vm.asInstance(v);

                table->forEachInt([&out](int64_t key, Value& value) { out.ints.emplace_back(key, value); });
                std::sort(out.ints.begin(), out.ints.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

                for (size_t slot = 0; slot < table->fieldCount(); ++slot)
                    out.fields.emplace_back(table->fieldName(slot), table->fieldValue(slot));

                return out;
            }

            // Every heap value reached from the arguments as they stood before the call, each retained
            // once more by the check so that none goes while it looks
            struct Snapshot
            {
                std::map<Value, Shallow> containers;
                std::map<Value, uint32_t> counts;   // After the check's own retain
                std::map<Value, int> rootOf;        // The argument it was first reached from
                std::vector<Value> reached;
            };

            // The number of places each value is held in among these containers
            std::map<Value, int> heldIn(const std::map<Value, Shallow>& containers)
            {
                std::map<Value, int> held;

                for (const auto& [container, shallow] : containers)
                    for (const Value& value : shallow.values())
                        ++held[value];

                return held;
            }

            const char* claimOf(uint32_t effect)
            {
                switch (effect)
                {
                    case WritesElements: return "WritesElements";
                    case Reorders: return "Reorders";
                    case WritesFields: return "WritesFields";
                    case AddsFields: return "AddsFields";
                    default: return "Reads";
                }
            }

            uint32_t fnv(const std::string& text)
            {
                uint32_t hash = 2166136261u;

                for (unsigned char c : text)
                {
                    hash ^= c;
                    hash *= 16777619u;
                }

                return hash;
            }

            // Type of a value as a spec writes it, for the lines
            const char* kindName(Value v)
            {
                if (IS_INT(v)) return "int";
                if (IS_DOUBLE(v)) return "float";
                if (IS_BOOL(v)) return "bool";
                if (IS_NONE(v)) return "none";
                if (IS_STRING(v)) return "string";
                if (IS_VECTOR(v)) return "list";
                if (IS_INSTANCE(v)) return "table";
                if (isCallable(v)) return "function";
                return "other";
            }

            class Checker
            {
            public:
                Checker(VM& vm, std::vector<std::string>* notes) : vm(vm), notes(notes) {}

                std::vector<std::string> lines;

                // "<name> spec <i>: ran R of S sets, T threw, U counts unread" in the notes, one a spec
                // run, `by` saying how its sets were made
                void noteCoverage(const std::string& by)
                {
                    if (not notes)
                        return;

                    for (const auto& [key, c] : coverage)
                        notes->push_back(key.first + " spec " + std::to_string(key.second) + ": ran " + std::to_string(c.ran) + " of " + std::to_string(c.sets) +
                                         " sets " + by + ", " + std::to_string(c.threw) + " threw, " + std::to_string(c.unread) + " counts unread");
                }

                void checkGenerated(const std::string& name, NativeFn fn, const NativeDeclaration& d, uint32_t seed)
                {
                    checkSpecs(name, fn, d.specs, seed);

                    for (const auto& overload : d.overloads)
                    {
                        checkSpecs(overload.hiddenName, overload.function, overload.specs, seed);
                        compareGenerated(name, fn, overload, seed);
                    }
                }

                void checkHand(const std::string& name, NativeFn fn, const NativeDeclaration& d, std::vector<std::vector<Value>>& sets)
                {
                    const auto shapes = shapesOf(name, d.specs);

                    for (size_t s = 0; s < sets.size(); ++s)
                    {
                        std::vector<Value>& args = sets[s];

                        // Each overload it fits is given a copy, beside the general function given another
                        for (const auto& overload : d.overloads)
                        {
                            const auto overloadShapes = shapesOf(overload.hiddenName, overload.specs);

                            for (size_t i = 0; i < overloadShapes.size(); ++i)
                            {
                                if (overloadShapes[i] and fitsShape(args, *overloadShapes[i], {}))
                                {
                                    compareOnce(name, fn, overload, i, args);
                                    checkOnCopy(overload.hiddenName, i, *overloadShapes[i], {}, overload.function, args);
                                    break;
                                }
                            }
                        }

                        bool fitted = false;

                        for (size_t i = 0; i < shapes.size() and not fitted; ++i)
                        {
                            if (shapes[i] and fitsShape(args, *shapes[i], {}))
                            {
                                fitted = true;
                                checkSet(name, i, *shapes[i], {}, fn, args);
                            }
                        }

                        if (not fitted)
                            lines.push_back(name + ": hand set " + std::to_string(s) + " fits none of its specs");

                        for (const Value& arg : args)
                            vm.releaseAndDelete(arg);
                    }
                }

                // Only parsed: a native not to be called here
                void parseOnly(const std::string& name, const NativeDeclaration& d)
                {
                    shapesOf(name, d.specs);

                    for (const auto& overload : d.overloads)
                        shapesOf(overload.hiddenName, overload.specs);
                }

            private:
                VM& vm;
                std::vector<std::string>* notes;
                std::mt19937 rng;
                std::set<std::string> said;

                // The size every container of a set is made with, -1 for any
                int forcedSize = -1;

                // What each spec was run on: sets made, sets that ran (did not throw), sets that threw,
                // and the values reached whose counts could not be read (a constant's, immortal)
                struct Coverage
                {
                    size_t sets = 0, ran = 0, threw = 0, unread = 0;
                };

                std::map<std::pair<std::string, size_t>, Coverage> coverage;

                // A broken claim, said once for its native, spec, claim and argument
                void report(const std::string& who, size_t spec, const std::string& claim, int arg, const std::string& what)
                {
                    const std::string key = who + "/" + std::to_string(spec) + "/" + claim + "/" + std::to_string(arg);

                    if (said.insert(key).second)
                        lines.push_back(who + " spec " + std::to_string(spec) + ": " + claim + ": " + what);
                }

                // Each spec parsed, its untested claims noted; nullopt where one does not parse (said)
                std::vector<std::optional<NativeShape>> shapesOf(const std::string& who, const std::vector<NativeSpec>& specs)
                {
                    std::vector<std::optional<NativeShape>> out;

                    for (size_t i = 0; i < specs.size(); ++i)
                    {
                        out.push_back(parseSpec(specs[i]));

                        if (not out.back())
                        {
                            std::string text = specs[i].result + " (";

                            for (size_t p = 0; p < specs[i].params.size(); ++p)
                                text += (p ? ", " : "") + specs[i].params[p].type;

                            report(who, i, "parse", -1, "does not parse: " + text + ")");
                        }

                        if (notes)
                        {
                            const std::pair<uint32_t, const char*> untested[] = {{Pure, "Pure"}, {Outside, "Outside"}, {RunsScripts, "RunsScripts"}};

                            for (const auto& [flag, word] : untested)
                            {
                                const std::string note = who + " spec " + std::to_string(i) + ": " + word + " trusted, not tested";

                                if ((specs[i].flags & flag) and std::find(notes->begin(), notes->end(), note) == notes->end())
                                    notes->push_back(note);
                            }
                        }
                    }

                    return out;
                }

                // ---- Making arguments ----------------------------------------------------------

                uint32_t below(uint32_t n) { return n == 0 ? 0 : rng() % n; }

                bool chance(uint32_t oneIn) { return below(oneIn) == 0; }

                // What a variable is bound to for a set: scalars, unions, a list or a table
                Type bindingChoice()
                {
                    switch (below(7))
                    {
                        case 0: return Type::of(Type::Int);
                        case 1: return Type::of(Type::Float);
                        case 2: return Type::of(Type::String);
                        case 3: return Type::of(Type::Int | Type::Float);
                        case 4: return Type::of(Type::Int | Type::String);
                        case 5: return Type::listOf(Type::of(Type::Int));
                        default: return Type::tableOf(Type::of(Type::Int | Type::String));
                    }
                }

                // A variable replaced by what it is bound to, none kept
                Type resolved(const Type& t, const Bindings& b)
                {
                    if (not (t.kinds & Type::Variable))
                        return t;

                    const auto it = b.find(t.variable);
                    Type out = it == b.end() ? Type::of(Type::Unknown) : it->second;

                    if (t.kinds & Type::None)
                        out.kinds |= Type::None;

                    return out;
                }

                // One kind of a union for a whole container, or a few of them: [int], [float] and
                // [int|float] all come from [int|float]
                Type narrowed(const Type& t)
                {
                    if (t.kinds & Type::Unknown)
                        return t;

                    std::vector<uint16_t> kinds;

                    for (uint16_t k = 1; k <= Type::Function; k <<= 1)
                        if (t.kinds & k)
                            kinds.push_back(k);

                    if (kinds.size() < 2)
                        return t;

                    Type out = t;
                    out.kinds = 0;

                    while (out.kinds == 0)
                        for (uint16_t k : kinds)
                            if (chance(2))
                                out.kinds |= k;

                    return out;
                }

                size_t containerSize(int depth)
                {
                    if (forcedSize >= 0)
                        return static_cast<size_t>(forcedSize);

                    return below(depth == 0 ? largestContainer + 1 : 4);
                }

                Value makeString()
                {
                    static const char* const pool[] = {"", "a", "b", "ab", "id", "name", "x y", " padded ", "Hello World", "a,b,c", "1", "2.5",
                                                       "line one\nline two", "a string long enough to live on the heap"};

                    return vm.createString(pool[below(sizeof(pool) / sizeof(pool[0]))]);
                }

                std::string fieldName()
                {
                    static const char* const pool[] = {"a", "b", "id", "name", "x", "a field name long enough for the heap"};

                    return pool[below(sizeof(pool) / sizeof(pool[0]))];
                }

                Value makeOf(uint16_t kind, const Type& t, const Bindings& b, int depth)
                {
                    switch (kind)
                    {
                        case Type::Int:
                        {
                            // Mostly small and not negative, so that an index or a count is one at times
                            const uint32_t roll = below(10);

                            if (roll == 0)
                                return makeIntValue(100 + below(900));

                            return makeIntValue(roll < 6 ? static_cast<int64_t>(below(4)) : static_cast<int64_t>(below(13)) - 3);
                        }

                        case Type::Float:
                        {
                            static const double pool[] = {-2.5, -1.0, 0.0, 0.5, 1.0, 1.5, 2.0, 3.25, 7.0, 100.75};
                            return makeDoubleValue(pool[below(sizeof(pool) / sizeof(pool[0]))]);
                        }

                        case Type::Bool:
                            return makeBoolValue(chance(2));

                        case Type::String:
                            return makeString();

                        case Type::None:
                            return makeNoneValue();

                        case Type::Function:
                            // Made by the script the call runs in (withFunctions): a function made by a
                            // script that has ended cannot be called
                            return depth == 0 ? UndefinedValue : makeNoneValue();

                        case Type::List:
                        {
                            const Value list = vm.createVector();
                            const Type element = narrowed(resolved(t.element ? *t.element : Type::of(Type::Unknown), b));
                            const size_t size = containerSize(depth);

                            for (size_t i = 0; i < size; ++i)
                                vm.asVector(list)->fields.push_back(make(element, b, depth + 1));

                            return list;
                        }

                        default:
                        {
                            const Value table = vm.createTable();
                            ObjInstance* instance = vm.asInstance(table);
                            const Type element = narrowed(resolved(t.element ? *t.element : Type::of(Type::Unknown), b));
                            const size_t size = containerSize(depth);
                            const bool run = chance(2);

                            for (size_t i = 0; i < size; ++i)
                            {
                                const Value value = make(element, b, depth + 1);

                                if (chance(2))
                                {
                                    const int64_t key = run ? static_cast<int64_t>(i) : static_cast<int64_t>(below(13)) - 2;

                                    if (instance->findInt(key) == nullptr)
                                        instance->addInt(key, value);
                                    else
                                        vm.releaseAndDelete(value);
                                }
                                else
                                {
                                    const std::string name = fieldName();

                                    if (not instance->hasField(name))
                                        instance->appendNewField(name, value);
                                    else
                                        vm.releaseAndDelete(value);
                                }
                            }

                            return table;
                        }
                    }
                }

                // A value of the type, the caller's to release. none sometimes where the type allows it
                Value make(const Type& given, const Bindings& b, int depth)
                {
                    const Type t = resolved(given, b);

                    if (t.kinds & Type::Unknown)
                    {
                        static const uint16_t scalars[] = {Type::Int, Type::Float, Type::String, Type::Bool, Type::None};
                        static const uint16_t all[] = {Type::Int, Type::Float, Type::String, Type::Bool, Type::None, Type::List, Type::Table};

                        const uint16_t kind = depth >= 1 ? scalars[below(5)] : all[below(7)];
                        return makeOf(kind, Type::of(Type::Unknown), b, depth);
                    }

                    if ((t.kinds & Type::None) and (t.kinds != Type::None) and chance(5))
                        return makeNoneValue();

                    std::vector<uint16_t> kinds;

                    for (uint16_t k = 1; k <= Type::Function; k <<= 1)
                        if ((t.kinds & k) and k != Type::None)
                            kinds.push_back(k);

                    if (kinds.empty())
                        return makeNoneValue();

                    return makeOf(kinds[below(static_cast<uint32_t>(kinds.size()))], t, b, depth);
                }

                // `body` run on a set `make` makes, each function in it to make (UndefinedValue) made: a
                // function that records each call's arguments into __specCalls, after a tag (1 for this
                // set's functions), and answers true one call in three. `again` gives body a second set
                // made the same way, whose functions are tagged 2 (none when the shape takes no function):
                // a later call, which may call a function the first was given. A set with one runs inside
                // a script, from a native the script calls: a script function is called only while a
                // script runs. The sets are made there too, as the script starts by making every heap
                // value then alive a constant, whose count is never read
                using Again = std::function<std::vector<Value>()>;

                void withSet(const NativeShape& shape, const std::function<std::vector<Value>()>& make, const std::function<void(const std::vector<Value>&, const Again&)>& body)
                {
                    std::vector<size_t> functionParams;

                    for (size_t i = 0; i < shape.parameters.size(); ++i)
                        if (shape.parameters[i].kinds & Type::Function)
                            functionParams.push_back(i);

                    if (functionParams.empty())
                    {
                        const std::vector<Value> args = make();
                        body(args, [] { return std::vector<Value>(); });
                        release(args);
                        return;
                    }

                    // Each made by a call, at run time: a function the script declares is a constant
                    std::string script = "var __specCalls = []\n";
                    std::string given, later;

                    for (size_t i : functionParams)
                    {
                        const Type& type = shape.parameters[i];
                        const size_t arity = type.function ? type.function->parameters.size() : 1;
                        const std::string maker = "__specMake" + std::to_string(i);
                        std::string params;

                        for (size_t k = 0; k < arity; ++k)
                            params += (k ? ", a" : "a") + std::to_string(k);

                        script += "fun " + maker + "(tag) {\n"
                                  "    var made = 0\n"
                                  "    return fun(" + params + ") {\n"
                                  "        __specCalls.push([tag" + (params.empty() ? "" : ", ") + params + "])\n"
                                  "        made = made + 1\n"
                                  "        return made % 3 == 0\n"
                                  "    }\n"
                                  "}\n";

                        given += (given.empty() ? "" : ", ") + maker + "(1)";
                        later += ", " + maker + "(2)";
                    }

                    script += "__specRun(" + given + later + ")\n";

                    bool ran = false;

                    const NativeFn run = [&](VM*, int count, Value* functions) -> Value {
                        // What each set made holds, released once body is done
                        std::vector<Value> held;

                        // A set made, its functions to make taken from the run of `first`
                        const auto fill = [&](size_t first) {
                            std::vector<Value> args = make();
                            held.insert(held.end(), args.begin(), args.end());

                            for (size_t i = 0; i < args.size(); ++i)
                            {
                                if (not IS_UNDEFINED(args[i]))
                                    continue;

                                const auto at = std::find(functionParams.begin(), functionParams.end(), std::min(i, shape.parameters.size() - 1));
                                const auto k = static_cast<int>(first + (at - functionParams.begin()));

                                args[i] = k < count ? vm.retainValue(functions[k]) : makeNoneValue();
                                held.push_back(args[i]);
                            }

                            return args;
                        };

                        ran = true;
                        body(fill(0), [&] { return fill(functionParams.size()); });

                        release(held);

                        return makeNoneValue();
                    };

                    vm.defineGlobal("__specRun", vm.createNativeFunction(run));

                    if (vm.interpretFromText(script) != InterpretResult::OK or not ran)
                        lines.push_back("the script giving the functions did not run: " + script + vm.testOutput);
                }

                Value recordings() const
                {
                    const Value calls = vm.findGlobal("__specCalls");

                    return IS_VECTOR(calls) ? calls : makeNoneValue();
                }

                // The calls recorded of the functions tagged `tag`
                size_t recordedOf(int64_t tag) const
                {
                    const Value calls = recordings();
                    size_t count = 0;

                    if (IS_VECTOR(calls))
                        for (const Value& call : vm.asVector(calls)->fields)
                            count += IS_VECTOR(call) and not vm.asVector(call)->fields.empty() and vm.asVector(call)->fields[0] == makeIntValue(tag);

                    return count;
                }

                void clearRecordings()
                {
                    const Value calls = recordings();

                    if (not IS_VECTOR(calls))
                        return;

                    std::vector<Value> held;
                    held.swap(vm.asVector(calls)->fields);

                    for (const Value& v : held)
                        vm.releaseAndDelete(v);
                }

                // The arguments of one set: each parameter's type, an optional run at the end left out
                // at times, a variadic last one given 0 to 3 times
                std::vector<Value> makeArguments(const NativeShape& shape, Bindings& b)
                {
                    for (const auto& variable : shape.variables)
                        b[variable] = bindingChoice();

                    size_t count = shape.parameters.size();

                    if (shape.variadic and count > 0)
                    {
                        count = count - 1 + below(4);
                    }
                    else
                    {
                        // A `?` param may be left out; an `any` one takes none, it is not optional
                        size_t firstOptional = count;

                        while (firstOptional > 0 and (shape.parameters[firstOptional - 1].kinds & Type::None))
                            --firstOptional;

                        if (firstOptional < count and chance(3))
                            count = firstOptional + below(static_cast<uint32_t>(count - firstOptional));
                    }

                    std::vector<Value> args;

                    for (size_t i = 0; i < count; ++i)
                        args.push_back(make(parameterType(shape, i), b, 0));

                    return args;
                }

                static const Type& parameterType(const NativeShape& shape, size_t i)
                {
                    return shape.parameters[std::min(i, shape.parameters.size() - 1)];
                }

                static size_t paramIndex(const NativeSpec& spec, size_t i)
                {
                    return std::min(i, spec.params.size() - 1);
                }

                // ---- Reading values ------------------------------------------------------------

                bool sameValue(Value a, Value b) const
                {
                    if (a == b)
                        return true;

                    return IS_STRING(a) and IS_STRING(b) and vm.asString(a) == vm.asString(b);
                }

                bool fits(Value v, const Type& t, const Bindings& b) const
                {
                    if (t.kinds & Type::Unknown)
                        return true;

                    if (t.kinds & Type::Variable)
                    {
                        if (IS_NONE(v) and (t.kinds & Type::None))
                            return true;

                        const auto it = b.find(t.variable);

                        return it == b.end() or fits(v, it->second, b);
                    }

                    if (IS_NONE(v))
                        return t.kinds & Type::None;

                    if (IS_INT(v))
                        return t.kinds & Type::Int;

                    if (IS_DOUBLE(v))
                        return t.kinds & Type::Float;

                    if (IS_BOOL(v))
                        return t.kinds & Type::Bool;

                    if (IS_STRING(v))
                        return t.kinds & Type::String;

                    if (isCallable(v))
                        return t.kinds & Type::Function;

                    if (IS_VECTOR(v) or IS_INSTANCE(v))
                    {
                        if (not (t.kinds & (IS_VECTOR(v) ? Type::List : Type::Table)))
                            return false;

                        if (not t.element)
                            return true;

                        for (const Value& entry : shallowOf(vm, v).values())
                            if (not fits(entry, *t.element, b))
                                return false;

                        return true;
                    }

                    return false;
                }

                // Whether a hand set is one this shape takes
                bool fitsShape(const std::vector<Value>& args, const NativeShape& shape, const Bindings& b) const
                {
                    if (not shape.variadic and args.size() > shape.parameters.size())
                        return false;

                    for (size_t i = 0; i < shape.parameters.size(); ++i)
                    {
                        if (i < args.size())
                        {
                            if (not fits(args[i], parameterType(shape, i), b))
                                return false;
                        }
                        else if (not (shape.variadic and i + 1 == shape.parameters.size()) and not (shape.parameters[i].kinds & Type::None))
                        {
                            return false;
                        }
                    }

                    return true;
                }

                std::string describe(Value v, int depth = 0) const
                {
                    if (IS_INT(v))
                        return std::to_string(AS_INT(v));

                    if (IS_DOUBLE(v))
                    {
                        char buffer[64];
                        const double d = AS_DOUBLE(v);
                        // A whole float keeps its point, apart from an int of its value
                        const bool whole = std::isfinite(d) and std::abs(d - std::floor(d)) < 1e-12;
                        std::snprintf(buffer, sizeof(buffer), whole ? "%.1f" : "%g", d);
                        return buffer;
                    }

                    if (IS_BOOL(v))
                        return AS_BOOL(v) ? "true" : "false";

                    if (IS_NONE(v))
                        return "none";

                    if (IS_STRING(v))
                        return "\"" + vm.asString(v) + "\"";

                    if (not isContainer(v))
                        return kindName(v);

                    if (depth > 2)
                        return IS_VECTOR(v) ? "[...]" : "{...}";

                    const Shallow shallow = shallowOf(vm, v);
                    std::string out = shallow.list ? "[" : "{";
                    bool first = true;

                    const auto add = [&](const std::string& text) {
                        out += (first ? "" : ", ") + text;
                        first = false;
                    };

                    if (shallow.list)
                    {
                        for (const Value& entry : shallow.entries)
                            add(describe(entry, depth + 1));
                    }
                    else
                    {
                        for (const auto& [key, value] : shallow.ints)
                            add(std::to_string(key) + ": " + describe(value, depth + 1));

                        for (const auto& [name, value] : shallow.fields)
                            add(name + ": " + describe(value, depth + 1));
                    }

                    return out + (shallow.list ? "]" : "}");
                }

                std::string describe(const std::vector<Value>& args) const
                {
                    std::string out = "(";

                    for (size_t i = 0; i < args.size(); ++i)
                        out += (i ? ", " : "") + describe(args[i]);

                    return out + ")";
                }

                // Equal as a script sees it, an int apart from a float of its value
                bool strictlyEqual(Value a, Value b, int depth = 0) const
                {
                    if (a == b)
                        return true;

                    if (IS_STRING(a) and IS_STRING(b))
                        return vm.asString(a) == vm.asString(b);

                    if (depth > 8 or IS_VECTOR(a) != IS_VECTOR(b) or IS_INSTANCE(a) != IS_INSTANCE(b) or not isContainer(a))
                        return false;

                    const Shallow x = shallowOf(vm, a);
                    const Shallow y = shallowOf(vm, b);

                    if (x.entries.size() != y.entries.size() or x.ints.size() != y.ints.size() or x.fields.size() != y.fields.size())
                        return false;

                    for (size_t i = 0; i < x.entries.size(); ++i)
                        if (not strictlyEqual(x.entries[i], y.entries[i], depth + 1))
                            return false;

                    for (size_t i = 0; i < x.ints.size(); ++i)
                        if (x.ints[i].first != y.ints[i].first or not strictlyEqual(x.ints[i].second, y.ints[i].second, depth + 1))
                            return false;

                    for (size_t i = 0; i < x.fields.size(); ++i)
                        if (x.fields[i].first != y.fields[i].first or not strictlyEqual(x.fields[i].second, y.fields[i].second, depth + 1))
                            return false;

                    return true;
                }

                // A copy sharing no list or table with it (strings and functions are shared: nothing
                // writes them), the caller's to release
                Value copyOf(Value v)
                {
                    if (IS_VECTOR(v))
                    {
                        const Value list = vm.createVector();

                        for (const Value& entry : shallowOf(vm, v).entries)
                            vm.asVector(list)->fields.push_back(copyOf(entry));

                        return list;
                    }

                    if (IS_INSTANCE(v))
                    {
                        const Shallow from = shallowOf(vm, v);
                        const Value table = vm.createTable();
                        ObjInstance* to = vm.asInstance(table);

                        for (const auto& [key, value] : from.ints)
                            to->addInt(key, copyOf(value));

                        for (const auto& [name, value] : from.fields)
                            to->appendNewField(name, copyOf(value));

                        return table;
                    }

                    return vm.retainValue(v);
                }

                std::vector<Value> copyOf(const std::vector<Value>& args)
                {
                    std::vector<Value> out;

                    for (const Value& arg : args)
                        out.push_back(copyOf(arg));

                    return out;
                }

                void release(const std::vector<Value>& values)
                {
                    for (const Value& v : values)
                        vm.releaseAndDelete(v);
                }

                // ---- One call ------------------------------------------------------------------

                Snapshot snapshot(const std::vector<Value>& args)
                {
                    Snapshot s;

                    std::function<void(Value, int)> reach = [&](Value v, int arg) {
                        if (not requiresRefCount(v) or s.counts.count(v))
                            return;

                        s.counts[v] = 0;
                        s.rootOf[v] = arg;
                        s.reached.push_back(v);

                        if (isContainer(v))
                        {
                            Shallow shallow = shallowOf(vm, v);

                            for (const Value& entry : shallow.values())
                                reach(entry, arg);

                            s.containers.emplace(v, std::move(shallow));
                        }
                    };

                    for (size_t i = 0; i < args.size(); ++i)
                        reach(args[i], static_cast<int>(i));

                    for (const Value& v : s.reached)
                    {
                        vm.retainValue(v);
                        s.counts[v] = VMPools::countOf(v);
                    }

                    return s;
                }

                // The entries an argument held before the call (its list entries, or its table values)
                std::vector<Value> entriesBefore(const Snapshot& s, Value arg) const
                {
                    const auto it = s.containers.find(arg);

                    return it == s.containers.end() ? std::vector<Value>() : it->second.values();
                }

                bool among(Value v, const std::vector<Value>& values) const
                {
                    for (const Value& x : values)
                        if (sameValue(v, x))
                            return true;

                    return false;
                }

                // Whose a value is in the lines: "argument 1" or "an entry of argument 1"
                std::string whose(const std::vector<Value>& args, const Snapshot& s, Value v) const
                {
                    for (size_t i = 0; i < args.size(); ++i)
                        if (args[i] == v)
                            return "argument " + std::to_string(i);

                    const auto it = s.rootOf.find(v);

                    return "an entry of argument " + std::to_string(it == s.rootOf.end() ? -1 : it->second);
                }

                // What the arguments that are this very value may have done to it, by their params
                uint32_t allowedOn(const NativeSpec& spec, const std::vector<Value>& args, Value v, bool& topLevel) const
                {
                    uint32_t allowed = 0;
                    topLevel = false;

                    for (size_t i = 0; i < args.size(); ++i)
                    {
                        if (args[i] == v)
                        {
                            topLevel = true;
                            allowed |= spec.params[paramIndex(spec, i)].effects;
                        }
                    }

                    return allowed;
                }

                void checkEffects(const std::string& who, size_t index, const NativeSpec& spec, const std::vector<Value>& args, const Snapshot& s)
                {
                    for (const auto& [container, before] : s.containers)
                    {
                        bool topLevel = false;
                        const uint32_t allowed = allowedOn(spec, args, container, topLevel);
                        const Shallow after = shallowOf(vm, container);
                        const int root = s.rootOf.at(container);
                        const std::string what = whose(args, s, container);

                        const auto refuse = [&](uint32_t effect, const std::string& how) {
                            report(who, index, claimOf(effect), root, what + " " + how + ", and the spec does not say " + claimOf(effect) +
                                   (topLevel ? "" : " (nothing may be written below an argument)"));
                        };

                        if (before.list)
                        {
                            if (after.entries == before.entries or (allowed & WritesElements))
                                continue;

                            std::vector<Value> x = before.entries, y = after.entries;
                            std::sort(x.begin(), x.end());
                            std::sort(y.begin(), y.end());

                            if (x != y)
                                refuse(WritesElements, "had its entries changed");
                            else if (not (allowed & Reorders))
                                refuse(Reorders, "had its entries reordered");

                            continue;
                        }

                        if (after.ints != before.ints and not (allowed & WritesElements))
                            refuse(WritesElements, "had its int keys written");

                        for (const auto& [name, value] : before.fields)
                        {
                            const auto found = std::find_if(after.fields.begin(), after.fields.end(), [&](const auto& f) { return f.first == name; });

                            if (found == after.fields.end())
                                refuse(WritesFields, "lost its field " + name);
                            else if (found->second != value and not (allowed & WritesFields))
                                refuse(WritesFields, "had its field " + name + " written");
                        }

                        for (const auto& [name, value] : after.fields)
                        {
                            const bool had = std::any_of(before.fields.begin(), before.fields.end(), [&](const auto& f) { return f.first == name; });

                            if (not had and not (allowed & AddsFields))
                                refuse(AddsFields, "was given the field " + name);
                        }
                    }
                }

                void checkResult(const std::string& who, size_t index, const NativeShape& shape, const Bindings& b, const std::vector<Value>& args, const Snapshot& s, Value result)
                {
                    const NativeSpec& spec = *shape.spec;
                    bool returnedDeclared = false;

                    for (size_t i = 0; i < spec.params.size(); ++i)
                    {
                        if (not (spec.params[i].effects & Returned))
                            continue;

                        returnedDeclared = true;

                        if (i < args.size() and result != args[i])
                            report(who, index, "Returned", static_cast<int>(i), "the result " + describe(result) + " is not argument " + std::to_string(i) + " itself");
                    }

                    const auto argument = [&](int8_t i) { return i >= 0 and static_cast<size_t>(i) < args.size() ? args[i] : makeNoneValue(); };

                    if (not returnedDeclared)
                    {
                        switch (spec.from.kind)
                        {
                            case ResultFrom::Fresh:
                                if (isContainer(result) and s.containers.count(result))
                                    report(who, index, "Fresh", s.rootOf.at(result), "the result is " + whose(args, s, result) + ", not a value of its own");
                                break;

                            case ResultFrom::EntryOf:
                                if (not (IS_NONE(result) and fits(result, shape.result, b)) and not among(result, entriesBefore(s, argument(spec.from.arg))))
                                    report(who, index, "EntryOf", spec.from.arg, "the result " + describe(result) + " is not an entry of argument " + std::to_string(spec.from.arg));
                                break;

                            case ResultFrom::FieldOf:
                            {
                                std::vector<Value> allowed = entriesBefore(s, argument(spec.from.arg));

                                if (spec.from.fallback >= 0)
                                    allowed.push_back(argument(spec.from.fallback));

                                if (not among(result, allowed))
                                    report(who, index, "FieldOf", spec.from.arg, "the result " + describe(result) + " is neither an entry of argument " +
                                           std::to_string(spec.from.arg) + " nor its fallback");
                                break;
                            }

                            case ResultFrom::Holding:
                            {
                                if (isContainer(result) and s.containers.count(result))
                                {
                                    report(who, index, "Holding", spec.from.arg, "the result is " + whose(args, s, result) + ", not a new one");
                                }
                                else if (isContainer(result))
                                {
                                    const std::vector<Value> held = entriesBefore(s, argument(spec.from.arg));

                                    for (const Value& entry : shallowOf(vm, result).values())
                                    {
                                        if (not among(entry, held))
                                        {
                                            report(who, index, "Holding", spec.from.arg, "the result holds " + describe(entry) + ", which argument " +
                                                   std::to_string(spec.from.arg) + " did not");
                                            break;
                                        }
                                    }
                                }
                                break;
                            }
                        }
                    }

                    if ((spec.flags & Measures) and not args.empty() and IS_INT(result))
                    {
                        int64_t length = -1;

                        if (IS_STRING(args[0]))
                            length = static_cast<int64_t>(vm.asString(args[0]).size());
                        else if (IS_VECTOR(args[0]))
                            length = static_cast<int64_t>(vm.asVector(args[0])->fields.size());
                        else if (IS_INSTANCE(args[0]))
                            length = static_cast<int64_t>(vm.asInstance(args[0])->entryCount());

                        if (length >= 0 and AS_INT(result) != length)
                            report(who, index, "Measures", 0, "the result " + describe(result) + " is not argument 0's length " + std::to_string(length));
                    }

                    // What a param puts into a list or table of a variable's widens that variable: push's
                    // [T] result holds T and what it was given
                    Bindings widened = b;

                    for (size_t i = 0; i < spec.params.size() and i < shape.parameters.size(); ++i)
                    {
                        const Placement& placement = spec.params[i].placement;

                        if (placement.kind == Placement::Nowhere or placement.into < 0 or static_cast<size_t>(placement.into) >= shape.parameters.size())
                            continue;

                        const Type& into = shape.parameters[placement.into];

                        if (not into.element or not (into.element->kinds & Type::Variable))
                            continue;

                        const Type& stored = shape.parameters[i];
                        const Type put = placement.kind == Placement::StoredIn ? stored : (stored.element ? *stored.element : Type::of(Type::Unknown));
                        const auto bound = widened.find(into.element->variable);

                        if (bound != widened.end())
                            bound->second = (put.kinds & Type::Unknown) ? Type::of(Type::Unknown) : bound->second.join(resolved(put, b));
                    }

                    if (not fits(result, shape.result, widened))
                        report(who, index, "result", -1, "the result " + describe(result) + " does not fit " + shape.result.text() + " on " + describe(args));
                }

                // Every value reached from the arguments is held as many times as the lists and tables
                // seen hold it (and the result), apart from what a param Keeps
                void checkCounts(const std::string& who, size_t index, const NativeSpec& spec, const std::vector<Value>& args, const Snapshot& s, Value result)
                {
                    std::map<Value, Shallow> after;

                    std::function<void(Value)> reach = [&](Value v) {
                        if (not isContainer(v) or after.count(v))
                            return;

                        Shallow shallow = shallowOf(vm, v);
                        const std::vector<Value> values = shallow.values();
                        after.emplace(v, std::move(shallow));

                        for (const Value& entry : values)
                            reach(entry);
                    };

                    for (const auto& [container, before] : s.containers)
                        reach(container);

                    reach(result);
                    reach(recordings());

                    const std::map<Value, int> heldBefore = heldIn(s.containers);
                    const std::map<Value, int> heldAfter = heldIn(after);

                    const auto held = [](const std::map<Value, int>& counts, Value v) {
                        const auto it = counts.find(v);
                        return it == counts.end() ? 0 : it->second;
                    };

                    for (const Value& v : s.reached)
                    {
                        const uint32_t before = s.counts.at(v);

                        if (before >= VMPools::immortalFloor)
                        {
                            ++coverage[{who, index}].unread;
                            continue;
                        }

                        int arg = -1;

                        for (size_t i = 0; i < args.size(); ++i)
                            if (args[i] == v)
                                arg = static_cast<int>(i);

                        const Param* param = arg >= 0 ? &spec.params[paramIndex(spec, arg)] : nullptr;

                        if (param and (param->effects & Keeps))
                            continue;

                        const int64_t expected = static_cast<int64_t>(before) - held(heldBefore, v) + held(heldAfter, v) + (result == v ? 1 : 0);
                        const int64_t off = static_cast<int64_t>(VMPools::countOf(v)) - expected;

                        if (off == 0)
                            continue;

                        const std::string by = (off > 0 ? "+" : "") + std::to_string(off);

                        if (param and param->calls.when == DuringCall)
                            report(who, index, "DuringCall", arg, "the function given as argument " + std::to_string(arg) + " is kept once the call returned (count " + by + ")");
                        else if (off > 0)
                            report(who, index, "Keeps", s.rootOf.at(v), whose(args, s, v) + " is kept (count " + by + "), and the spec does not say Keeps");
                        else
                            report(who, index, "count", s.rootOf.at(v), whose(args, s, v) + " is released once too often (count " + by + ")");
                    }
                }

                // Each recorded call's arguments come from where the contract says
                void checkCalls(const std::string& who, size_t index, const NativeShape& shape, const Bindings& b, const std::vector<Value>& args, const Snapshot& s)
                {
                    const NativeSpec& spec = *shape.spec;
                    const Value calls = recordings();

                    if (not IS_VECTOR(calls))
                        return;

                    for (size_t i = 0; i < args.size() and i < spec.params.size(); ++i)
                    {
                        const CallContract& contract = spec.params[i].calls;

                        if (contract.with.kind == Source::Unsaid or not isCallable(args[i]))
                            continue;

                        const Value from = contract.with.arg >= 0 and static_cast<size_t>(contract.with.arg) < args.size() ? args[contract.with.arg] : makeNoneValue();
                        const Type& type = shape.parameters[i];

                        for (const Value& call : vm.asVector(calls)->fields)
                        {
                            const std::vector<Value>& recorded = vm.asVector(call)->fields;

                            // The tag first: only the calls of this set's own functions
                            if (recorded.empty() or recorded[0] != makeIntValue(1))
                                continue;

                            const std::vector<Value> given(recorded.begin() + 1, recorded.end());

                            for (size_t k = 0; k < given.size(); ++k)
                            {
                                const Value v = given[k];
                                bool ok = true;

                                switch (contract.with.kind)
                                {
                                    case Source::ElementsOf:
                                        ok = among(v, entriesBefore(s, from));
                                        break;

                                    case Source::KeysOf:
                                    {
                                        const auto it = s.containers.find(from);
                                        ok = false;

                                        if (it != s.containers.end())
                                        {
                                            for (const auto& [key, value] : it->second.ints)
                                                ok = ok or (IS_INT(v) and AS_INT(v) == key);

                                            for (const auto& [name, value] : it->second.fields)
                                                ok = ok or (IS_STRING(v) and vm.asString(v) == name);
                                        }
                                        break;
                                    }

                                    default:
                                        ok = not type.function or type.function->parameters.empty() or
                                             fits(v, type.function->parameters[std::min(k, type.function->parameters.size() - 1)], b);
                                        break;
                                }

                                if (not ok)
                                    report(who, index, "CalledWith", static_cast<int>(i), "the function given as argument " + std::to_string(i) + " was called with " +
                                           describe(v) + ", which its contract does not give");
                            }
                        }
                    }
                }

                // The native called on `args` (the caller's) and every claim of the spec held against
                // what it did. Returns false when it threw
                bool checkSet(const std::string& who, size_t index, const NativeShape& shape, const Bindings& b, NativeFn fn, const std::vector<Value>& args, std::string* error = nullptr)
                {
                    const NativeSpec& spec = *shape.spec;

                    clearRecordings();

                    Snapshot s = snapshot(args);
                    std::vector<Value> given = args;
                    Value result = makeNoneValue();
                    bool threw = false;

                    try
                    {
                        result = fn(&vm, static_cast<int>(given.size()), given.data());
                    }
                    catch (const std::exception& e)
                    {
                        threw = true;

                        if (error)
                            *error = e.what();
                    }

                    Coverage& counted = coverage[{who, index}];
                    ++counted.sets;
                    ++(threw ? counted.threw : counted.ran);

                    if (not threw)
                    {
                        checkEffects(who, index, spec, args, s);
                        checkResult(who, index, shape, b, args, s, result);
                        checkCalls(who, index, shape, b, args, s);
                        checkCounts(who, index, spec, args, s, result);

                        vm.releaseAndDelete(result);
                    }

                    // The recordings stay till the next set: a later call (checkSpecs) is told from them
                    release(s.reached);

                    return not threw;
                }

                // DuringCall: the native called once more on a set of its own, which may call a function
                // the first call was given and kept (its count may not show it: kept without a retain)
                void calledLater(const std::string& who, size_t index, const NativeSpec& spec, NativeFn fn, const std::vector<Value>& args, const Again& again)
                {
                    int during = -1;

                    for (size_t i = 0; i < spec.params.size() and i < args.size() and during < 0; ++i)
                        if (spec.params[i].calls.when == DuringCall and isCallable(args[i]))
                            during = static_cast<int>(i);

                    if (during < 0)
                        return;

                    const size_t before = recordedOf(1);
                    std::vector<Value> later = again();

                    try
                    {
                        vm.releaseAndDelete(fn(&vm, static_cast<int>(later.size()), later.data()));
                    }
                    catch (const std::exception&)
                    {
                    }

                    if (recordedOf(1) != before)
                        report(who, index, "DuringCall", during, "the function given as argument " + std::to_string(during) +
                               " was called by a later call of the native, once its own call had returned");
                }

                // checkSet on a copy of the arguments, which stay as they are
                void checkOnCopy(const std::string& who, size_t index, const NativeShape& shape, const Bindings& b, NativeFn fn, const std::vector<Value>& args)
                {
                    const std::vector<Value> copy = copyOf(args);
                    checkSet(who, index, shape, b, fn, copy);
                    release(copy);
                }

                void checkSpecs(const std::string& who, NativeFn fn, const std::vector<NativeSpec>& specs, uint32_t seed)
                {
                    const auto shapes = shapesOf(who, specs);

                    for (size_t index = 0; index < shapes.size(); ++index)
                    {
                        if (not shapes[index])
                            continue;

                        rng.seed(seed ^ fnv(who + "/" + std::to_string(index)));

                        size_t thrown = 0;
                        std::string firstError;

                        for (size_t set = 0; set < setsPerSpec; ++set)
                        {
                            // The first sets have their lists and tables empty, then of one entry
                            forcedSize = set < 2 ? static_cast<int>(set) : -1;

                            Bindings b;

                            withSet(*shapes[index], [&] { return makeArguments(*shapes[index], b); }, [&](const std::vector<Value>& args, const Again& again) {
                                std::string error;

                                if (not checkSet(who, index, *shapes[index], b, fn, args, &error))
                                {
                                    if (thrown++ == 0)
                                        firstError = error + " on " + describe(args);

                                    return;
                                }

                                calledLater(who, index, specs[index], fn, args, again);
                            });
                        }

                        forcedSize = -1;

                        if (thrown == setsPerSpec)
                            report(who, index, "types", -1, "every argument set made from its types threw, the first: " + firstError);
                    }
                }

                // ---- An overload beside the general function -----------------------------------

                // The overload and the general function on equal copies of `args`: the same result, the
                // same arguments after
                void compareOnce(const std::string& name, NativeFn general, const NativeOverload& overload, size_t index, const std::vector<Value>& args)
                {
                    std::vector<Value> a = copyOf(args), o = copyOf(args);
                    Value ra = makeNoneValue(), ro = makeNoneValue();
                    bool threwA = false, threwO = false;

                    try { ra = general(&vm, static_cast<int>(a.size()), a.data()); } catch (const std::exception&) { threwA = true; }
                    try { ro = overload.function(&vm, static_cast<int>(o.size()), o.data()); } catch (const std::exception&) { threwO = true; }

                    std::string differs;

                    if (threwA != threwO)
                    {
                        differs = threwO ? "it threw where " + name + " did not" : name + " threw where it did not";
                    }
                    else if (not threwA)
                    {
                        int argA = -1, argO = -1;

                        for (size_t i = 0; i < a.size(); ++i)
                        {
                            if (ra == a[i]) argA = static_cast<int>(i);
                            if (ro == o[i]) argO = static_cast<int>(i);
                        }

                        if (argA != argO or (argA < 0 and not strictlyEqual(ra, ro)))
                            differs = "its result " + describe(ro) + " is not " + name + "'s " + describe(ra);

                        for (size_t i = 0; i < a.size() and differs.empty(); ++i)
                            if (not strictlyEqual(a[i], o[i]))
                                differs = "it leaves argument " + std::to_string(i) + " " + describe(o[i]) + " where " + name + " leaves " + describe(a[i]);
                    }

                    if (not differs.empty())
                        report(overload.hiddenName, index, "overload", -1, "differs from " + name + " on " + describe(args) + ": " + differs);

                    if (not threwA)
                        vm.releaseAndDelete(ra);

                    if (not threwO)
                        vm.releaseAndDelete(ro);

                    release(a);
                    release(o);
                }

                void compareGenerated(const std::string& name, NativeFn general, const NativeOverload& overload, uint32_t seed)
                {
                    std::vector<std::optional<NativeShape>> shapes;

                    for (const auto& spec : overload.specs)
                        shapes.push_back(parseSpec(spec));

                    for (size_t index = 0; index < shapes.size(); ++index)
                    {
                        if (not shapes[index])
                            continue;

                        rng.seed(seed ^ fnv(overload.hiddenName + "/general/" + std::to_string(index)));

                        for (size_t set = 0; set < setsPerSpec; ++set)
                        {
                            forcedSize = set < 2 ? static_cast<int>(set) : -1;

                            Bindings b;

                            withSet(*shapes[index], [&] { return makeArguments(*shapes[index], b); },
                                    [&](const std::vector<Value>& args, const Again&) { compareOnce(name, general, overload, index, args); });
                        }

                        forcedSize = -1;
                    }
                }
            };
        }

        std::vector<std::string> checkNative(VM& vm, const std::string& name, NativeFn fn, const NativeDeclaration& d, uint32_t seed, std::vector<std::string>* notes)
        {
            Checker checker(vm, notes);
            checker.checkGenerated(name, fn, d, seed);
            checker.noteCoverage("made from its types");
            return checker.lines;
        }

        std::vector<std::string> checkNativeOn(VM& vm, const std::string& name, NativeFn fn, const NativeDeclaration& d, std::vector<std::vector<Value>> argumentSets, std::vector<std::string>* notes)
        {
            Checker checker(vm, notes);
            checker.checkHand(name, fn, d, argumentSets);
            checker.noteCoverage("by hand");
            return checker.lines;
        }

        std::vector<std::string> checkModules(VM& vm, const std::set<std::string>& skip, std::vector<std::string>* notes)
        {
            std::vector<std::string> modules;

            for (const auto& [module, data] : vm.nativeModules)
                modules.push_back(module);

            std::sort(modules.begin(), modules.end());

            std::vector<std::string> lines;

            for (const auto& module : modules)
            {
                const auto& data = vm.nativeModules.at(module);

                for (const auto& [name, declaration] : data.declarations)
                {
                    std::vector<std::string> found;

                    if (skip.count(module))
                    {
                        Checker checker(vm, notes);
                        checker.parseOnly(name, declaration);
                        found = checker.lines;
                    }
                    else
                    {
                        const auto fn = data.functions.find(name);

                        if (fn == data.functions.end())
                            found.push_back(name + ": declared by the module " + module + ", which has no function of that name");
                        else
                            found = checkNative(vm, name, fn->second, declaration, fnv(name), notes);
                    }

                    lines.insert(lines.end(), found.begin(), found.end());
                }
            }

            return lines;
        }
    }
}
