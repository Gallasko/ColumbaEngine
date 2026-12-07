#include "stdafx.h"

#include "native_facts.h"

#include "Compiler/vm.h"
#include "Helpers/base_native_specs.h"
#include "Interpreter/typespec.h"

#include <cctype>
#include <set>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            namespace
            {
                // The names of the variables a type holds, at any depth
                void variablesIn(const Type& t, std::set<std::string>& out)
                {
                    if (not t.variable.empty())
                        out.insert(t.variable);

                    if (t.element)
                        variablesIn(*t.element, out);

                    if (t.function)
                    {
                        for (const Type& parameter : t.function->parameters)
                            variablesIn(parameter, out);

                        variablesIn(t.function->result, out);
                    }
                }

                // A recursive descent over one type text. Every failure is a nullopt, nothing is reported
                class SpecParser
                {
                public:
                    // Whether a trailing `...` ends the text
                    enum class Variadic { Refuse, Allow };

                    // Whether an item may end in `?`
                    enum class OptionalMark { Refuse, Allow };

                    // Lists and tables may nest this deep; a third level is not a type
                    static constexpr int MaxSpecNesting = 2;

                    SpecParser(const std::string& text, const std::vector<std::string>& variables) : text(text), variables(variables) {}

                    // A whole text: a union, then `...` when allowed, then nothing
                    std::optional<Type> parseWhole(Variadic allowVariadic, bool* variadic)
                    {
                        auto type = parseUnion(0);

                        if (type and allowVariadic == Variadic::Allow and text.compare(skipped(), 3, "...") == 0)
                        {
                            pos = skipped() + 3;
                            *variadic = true;
                        }

                        if (not type or skipped() != text.size())
                            return std::nullopt;

                        return type;
                    }

                private:
                    const std::string& text;
                    const std::vector<std::string>& variables;
                    size_t pos = 0;

                    size_t skipped()
                    {
                        while (pos < text.size() and (text[pos] == ' ' or text[pos] == '\t'))
                            ++pos;

                        return pos;
                    }

                    bool eat(char c)
                    {
                        if (skipped() < text.size() and text[pos] == c)
                        {
                            ++pos;
                            return true;
                        }

                        return false;
                    }

                    bool eat(const char* word)
                    {
                        const std::string w(word);

                        if (text.compare(skipped(), w.size(), w) == 0)
                        {
                            pos += w.size();
                            return true;
                        }

                        return false;
                    }

                    // item ('|' item)*, `levels` the lists and tables already open
                    std::optional<Type> parseUnion(int levels)
                    {
                        auto first = parseItem(levels, OptionalMark::Allow);

                        if (not first)
                            return std::nullopt;

                        Type out = *first;

                        while (eat('|'))
                        {
                            auto next = parseItem(levels, OptionalMark::Allow);

                            if (not next)
                                return std::nullopt;

                            // A joined type keeps one variable name, so a union of two different ones says nothing
                            std::set<std::string> names;
                            variablesIn(out, names);
                            variablesIn(*next, names);

                            if (names.size() > 1)
                                return std::nullopt;

                            out = out.join(*next);
                        }

                        return out;
                    }

                    // base '?'?; the `?` of a function type is the whole function's, so a result takes none
                    std::optional<Type> parseItem(int levels, OptionalMark allowOptional)
                    {
                        auto base = parseBase(levels);

                        if (not base)
                            return std::nullopt;

                        if (allowOptional == OptionalMark::Allow and eat('?'))
                            return base->kinds & Type::Unknown ? *base : withNone(*base);

                        return base;
                    }

                    static Type withNone(Type t)
                    {
                        t.kinds |= Type::None;
                        return t;
                    }

                    std::optional<Type> parseBase(int levels)
                    {
                        if (eat('['))
                        {
                            if (levels >= MaxSpecNesting)
                                return std::nullopt;

                            auto element = parseUnion(levels + 1);

                            if (not element or not eat(']'))
                                return std::nullopt;

                            return Type::listOf(*element);
                        }

                        if (eat('{'))
                        {
                            if (levels >= MaxSpecNesting)
                                return std::nullopt;

                            auto element = parseUnion(levels + 1);

                            if (not element or not eat('}'))
                                return std::nullopt;

                            return Type::tableOf(*element);
                        }

                        if (eat('('))
                            return parseFunction(levels);

                        return parseName();
                    }

                    std::optional<Type> parseFunction(int levels)
                    {
                        auto shape = std::make_shared<FunctionShape>();

                        if (not eat(')'))
                        {
                            do
                            {
                                auto parameter = parseUnion(levels);

                                if (not parameter)
                                    return std::nullopt;

                                shape->parameters.push_back(*parameter);
                            }
                            while (eat(','));

                            if (eat("..."))
                                shape->variadic = true;

                            if (not eat(')'))
                                return std::nullopt;
                        }

                        if (not eat("->"))
                            return std::nullopt;

                        auto result = parseItem(levels, OptionalMark::Refuse);

                        if (not result)
                            return std::nullopt;

                        shape->result = *result;

                        Type t = Type::of(Type::Function);
                        t.function = shape;
                        return t;
                    }

                    std::optional<Type> parseName()
                    {
                        const size_t start = skipped();

                        while (pos < text.size() and (std::isalnum(static_cast<unsigned char>(text[pos])) or text[pos] == '_'))
                            ++pos;

                        if (pos == start)
                            return std::nullopt;

                        const std::string name = text.substr(start, pos - start);

                        for (const auto& variable : variables)
                        {
                            if (variable == name)
                            {
                                Type t = Type::of(Type::Variable);
                                t.variable = name;
                                return t;
                            }
                        }

                        if (name == "none")
                            return Type::of(Type::None);

                        const TypeSpecPtr spec = parseTypeText(name);

                        if (not spec)
                            return std::nullopt;

                        return Type::fromSpec(*spec);
                    }
                };

                std::string trimmed(const std::string& s)
                {
                    const size_t start = s.find_first_not_of(" \t");

                    if (start == std::string::npos)
                        return "";

                    return s.substr(start, s.find_last_not_of(" \t") - start + 1);
                }

                // "<T,U> rest" -> {T, U} and "rest"; false for a header that is not closed
                bool splitHeader(const std::string& result, std::vector<std::string>& variables, std::string& rest)
                {
                    const std::string text = trimmed(result);

                    if (text.empty() or text[0] != '<')
                    {
                        rest = text;
                        return true;
                    }

                    const size_t close = text.find('>');

                    if (close == std::string::npos)
                        return false;

                    size_t from = 1;

                    while (from <= close)
                    {
                        size_t comma = text.find(',', from);

                        if (comma == std::string::npos or comma > close)
                            comma = close;

                        const std::string name = trimmed(text.substr(from, comma - from));

                        if (name.empty())
                            return false;

                        variables.push_back(name);
                        from = comma + 1;
                    }

                    rest = trimmed(text.substr(close + 1));
                    return true;
                }
            }

            std::optional<NativeShape> parseSpec(const NativeSpec& spec)
            {
                NativeShape shape;
                shape.spec = &spec;

                std::string resultText;

                if (not splitHeader(spec.result, shape.variables, resultText))
                    return std::nullopt;

                bool unused = false;
                auto result = SpecParser(resultText, shape.variables).parseWhole(SpecParser::Variadic::Refuse, &unused);

                if (not result)
                    return std::nullopt;

                shape.result = *result;

                for (size_t i = 0; i < spec.params.size(); ++i)
                {
                    bool variadic = false;
                    const bool last = i + 1 == spec.params.size();
                    const auto allowVariadic = last ? SpecParser::Variadic::Allow : SpecParser::Variadic::Refuse;
                    auto parameter = SpecParser(spec.params[i].type, shape.variables).parseWhole(allowVariadic, &variadic);

                    if (not parameter)
                        return std::nullopt;

                    shape.variadic = variadic;
                    shape.parameters.push_back(*parameter);
                }

                return shape;
            }

            NativeFacts::NativeFacts(const VM* vm) : vm(vm) {}

            const NativeDeclaration* NativeFacts::declaration(const std::string& name) const
            {
                return vm ? vm->nativeDeclarationOf(name) : baseNativeSpecs().lookup(name);
            }

            const std::vector<NativeShape>& NativeFacts::shapes(const std::string& name) const
            {
                const auto cached = cache.find(name);

                if (cached != cache.end())
                    return cached->second;

                std::vector<NativeShape>& parsed = cache[name];

                if (const NativeDeclaration* found = declaration(name))
                {
                    for (const NativeSpec& spec : found->specs)
                    {
                        auto shape = parseSpec(spec);

                        // All or none: the shapes left could claim more than the native does (one of
                        // them read as the native's every call, a result where it raises)
                        if (not shape)
                        {
                            parsed.clear();
                            break;
                        }

                        parsed.push_back(std::move(*shape));
                    }
                }

                return parsed;
            }

            namespace
            {
                // A type that may hold a list or a table: a variable or unknown may
                bool mayBeTable(const Type& t)
                {
                    return t.kinds & (Type::List | Type::Table | Type::Unknown | Type::Variable);
                }

                // Read, and maybe returned, nothing else: not written, not put anywhere, not called
                bool readOnlyParam(const Param& param, const Type& type)
                {
                    return (param.effects & ~(Reads | Returned)) == 0 and param.placement.kind == Placement::Nowhere and
                           param.calls.with.kind == Source::Unsaid and not (type.kinds & Type::Function);
                }

                bool storedInFirst(const Param& param)
                {
                    return param.placement.kind == Placement::StoredIn and param.placement.into == 0;
                }

                NativeKind kindOfShape(const NativeShape& shape)
                {
                    const NativeSpec& spec = *shape.spec;

                    // What no kind has a word for reads as an unknown call
                    if (spec.flags & (RunsScripts | Outside))
                        return NativeKind::None;

                    for (size_t i = 0; i < spec.params.size(); ++i)
                    {
                        const Param& param = spec.params[i];

                        if ((param.effects & (Keeps | Reorders)) or param.calls.with.kind != Source::Unsaid or
                            (shape.parameters[i].kinds & Type::Function))
                            return NativeKind::None;
                    }

                    // Before the field writes are refused: merge adds and writes the fields of its first,
                    // and Merge is what the analyses model for that
                    if (spec.params.size() > 1 and spec.params[1].placement.kind == Placement::EntriesStoredIn and spec.params[1].placement.into == 0)
                        return NativeKind::Merge;

                    for (const Param& param : spec.params)
                    {
                        if (param.effects & (WritesFields | AddsFields))
                            return NativeKind::None;
                    }

                    if (not spec.params.empty() and (spec.params[0].effects & WritesElements))
                    {
                        if (spec.params.size() > 1 and storedInFirst(spec.params[1]))
                            return NativeKind::Push;

                        if (spec.params.size() > 2 and storedInFirst(spec.params[2]))
                            return NativeKind::Insert;

                        if (spec.from.kind == ResultFrom::EntryOf and spec.from.arg == 0)
                            return NativeKind::Take;

                        return NativeKind::None;
                    }

                    for (size_t i = 0; i < spec.params.size(); ++i)
                    {
                        if (not readOnlyParam(spec.params[i], shape.parameters[i]))
                            return NativeKind::None;
                    }

                    switch (spec.from.kind)
                    {
                        case ResultFrom::FieldOf: return NativeKind::Lookup;
                        case ResultFrom::EntryOf: return NativeKind::Entry;
                        case ResultFrom::Holding: return NativeKind::Copy;
                        case ResultFrom::Fresh: break;
                    }

                    for (const Param& param : spec.params)
                    {
                        if (param.effects & Returned)
                            return NativeKind::None;
                    }

                    return NativeKind::Fresh;
                }

                // Whether every shape of a name holds, false for a name with none
                template <typename Pred>
                bool everyShape(const std::vector<NativeShape>& shapes, Pred holds)
                {
                    if (shapes.empty())
                        return false;

                    for (const NativeShape& shape : shapes)
                    {
                        if (not holds(shape))
                            return false;
                    }

                    return true;
                }
            }

            NativeKind NativeFacts::kindOf(const std::string& name) const
            {
                const auto& all = shapes(name);

                if (all.empty())
                    return NativeKind::None;

                const NativeKind first = kindOfShape(all.front());

                for (const NativeShape& shape : all)
                {
                    if (kindOfShape(shape) != first)
                        return NativeKind::None;
                }

                return first;
            }

            bool NativeFacts::makesTable(const std::string& name) const
            {
                if (kindOf(name) != NativeKind::Fresh)
                    return false;

                for (const NativeShape& shape : shapes(name))
                {
                    if (mayBeTable(shape.result))
                        return true;
                }

                return false;
            }

            bool NativeFacts::readOnly(const std::string& name) const
            {
                return everyShape(shapes(name), [](const NativeShape& shape) {
                    if (shape.spec->flags & RunsScripts)
                        return false;

                    for (size_t i = 0; i < shape.spec->params.size(); ++i)
                    {
                        if (not readOnlyParam(shape.spec->params[i], shape.parameters[i]))
                            return false;
                    }

                    return true;
                });
            }

            bool NativeFacts::reorderable(const std::string& name) const
            {
                return readOnly(name) and everyShape(shapes(name), [](const NativeShape& shape) {
                    const uint32_t flags = shape.spec->flags;
                    return (flags & Pure) and (flags & NoRaise) and not (flags & Outside);
                });
            }

            bool NativeFacts::listWriter(const std::string& name) const
            {
                return everyShape(shapes(name), [](const NativeShape& shape) {
                    return not (shape.spec->flags & RunsScripts) and not shape.parameters.empty() and
                           (shape.parameters[0].kinds & Type::List) and (shape.spec->params[0].effects & WritesElements);
                });
            }

            bool NativeFacts::returnsEntry(const std::string& name) const
            {
                return everyShape(shapes(name), [](const NativeShape& shape) {
                    return shape.spec->from.kind == ResultFrom::EntryOf and shape.spec->from.arg == 0;
                });
            }

            bool NativeFacts::returnsFirst(const std::string& name) const
            {
                // Any spec, not every: an alias one shape makes is one the name may make
                for (const NativeShape& shape : shapes(name))
                {
                    if (not shape.spec->params.empty() and (shape.spec->params[0].effects & Returned))
                        return true;
                }

                return false;
            }

            bool NativeFacts::noTable(const std::string& name) const
            {
                // A variable may be bound to a table at a call, so it counts as one
                return everyShape(shapes(name), [](const NativeShape& shape) {
                    return not (shape.spec->flags & RunsScripts) and not mayBeTable(shape.result);
                });
            }

            bool NativeFacts::measures(const std::string& name) const
            {
                return everyShape(shapes(name), [](const NativeShape& shape) { return (shape.spec->flags & Measures) != 0; });
            }

            std::optional<size_t> NativeFacts::storedFrom(const std::string& name) const
            {
                std::optional<size_t> found;
                bool first = true;

                for (const NativeShape& shape : shapes(name))
                {
                    std::optional<size_t> at;

                    for (size_t i = 0; i < shape.spec->params.size(); ++i)
                    {
                        if (storedInFirst(shape.spec->params[i]))
                            at = i;
                    }

                    if (not first and at != found)
                        return std::nullopt;

                    found = at;
                    first = false;
                }

                return found;
            }

            const std::set<std::string>& NativeFacts::listMethodNatives() const
            {
                if (writers)
                    return *writers;

                std::set<std::string> names;

                if (vm)
                {
                    for (const auto& [name, declaration] : vm->globalDeclarations)
                        names.insert(name);

                    for (const auto& [module, data] : vm->nativeModules)
                        for (const auto& [name, declaration] : data.declarations)
                            names.insert(name);
                }
                else
                {
                    for (const auto& [name, declaration] : baseNativeSpecs())
                        names.insert(name);
                }

                std::set<std::string> out;

                for (const std::string& name : names)
                {
                    bool measuresList = false;

                    if (measures(name))
                    {
                        for (const NativeShape& shape : shapes(name))
                            measuresList = measuresList or (not shape.parameters.empty() and (shape.parameters[0].kinds & Type::List));
                    }

                    if (listWriter(name) or measuresList)
                        out.insert(name);
                }

                writers = std::move(out);
                return *writers;
            }

            bool NativeFacts::isListMethod(const std::string& m) const
            {
                // `__len` takes any value too: one list shape is enough
                for (const NativeShape& shape : shapes(listNativeName(m)))
                {
                    if (not shape.parameters.empty() and (shape.parameters[0].kinds & Type::List))
                        return true;
                }

                return false;
            }

            namespace
            {
                // What a shape calls its argument `argument` with (callArgumentsOf), nullopt when it does not call
                // it only during the call, with entries or keys of another argument, and keeps nothing of it
                std::optional<std::vector<std::pair<size_t, Given>>> calledWith(const NativeShape& shape, size_t argument)
                {
                    const NativeSpec& spec = *shape.spec;

                    if ((spec.flags & (RunsScripts | Outside)) or argument >= spec.params.size())
                        return std::nullopt;

                    const Param& param = spec.params[argument];
                    const Source& with = param.calls.with;

                    // Called after the call, it is kept: what calls it then is not known
                    if (param.calls.when != DuringCall or (with.kind != Source::ElementsOf and with.kind != Source::KeysOf) or with.arg < 0)
                        return std::nullopt;

                    if ((param.effects & ~Reads) != 0 or param.placement.kind != Placement::Nowhere)
                        return std::nullopt;

                    const Type& type = shape.parameters[argument];

                    if (not (type.kinds & Type::Function) or not type.function)
                        return std::nullopt;

                    const Given given = with.kind == Source::KeysOf ? GivenKey : GivenEntry;
                    return std::vector<std::pair<size_t, Given>>(type.function->parameters.size(), {static_cast<size_t>(with.arg), given});
                }
            }

            bool NativeFacts::callsArgument(const std::string& name, size_t argument) const
            {
                return not callArgumentsOf(name, argument).empty();
            }

            std::vector<std::pair<size_t, Given>> NativeFacts::callArgumentsOf(const std::string& name, size_t argument) const
            {
                const auto& all = shapes(name);

                if (all.empty())
                    return {};

                std::vector<std::pair<size_t, Given>> out;

                // Every spec must call it so, of the same argument, with as many; what each gives a parameter is joined
                for (const NativeShape& shape : all)
                {
                    const auto with = calledWith(shape, argument);

                    if (not with or with->empty() or (not out.empty() and (with->front().first != out.front().first or with->size() != out.size())))
                        return {};

                    if (out.empty())
                        out.assign(with->size(), {with->front().first, Given(0)});

                    for (size_t i = 0; i < with->size(); ++i)
                        out[i].second = Given(out[i].second | (*with)[i].second);
                }

                return out;
            }

            std::optional<size_t> NativeFacts::arity(const std::string& name) const
            {
                const auto& all = shapes(name);

                if (all.empty())
                    return std::nullopt;

                return all.front().parameters.size();
            }
        }
    }
}
