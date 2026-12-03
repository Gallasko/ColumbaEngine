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
                    SpecParser(const std::string& text, const std::vector<std::string>& variables) : text(text), variables(variables) {}

                    // A whole text: a union, then `...` when allowed, then nothing
                    std::optional<Type> parseWhole(bool allowVariadic, bool* variadic)
                    {
                        auto type = parseUnion(0);

                        if (type and allowVariadic and text.compare(skipped(), 3, "...") == 0)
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
                        auto first = parseItem(levels, true);

                        if (not first)
                            return std::nullopt;

                        Type out = *first;

                        while (eat('|'))
                        {
                            auto next = parseItem(levels, true);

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
                    std::optional<Type> parseItem(int levels, bool allowOptional)
                    {
                        auto base = parseBase(levels);

                        if (not base)
                            return std::nullopt;

                        if (allowOptional and eat('?'))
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
                            if (levels >= 2)
                                return std::nullopt;

                            auto element = parseUnion(levels + 1);

                            if (not element or not eat(']'))
                                return std::nullopt;

                            return Type::listOf(*element);
                        }

                        if (eat('{'))
                        {
                            if (levels >= 2)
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

                        auto result = parseItem(levels, false);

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
                auto result = SpecParser(resultText, shape.variables).parseWhole(false, &unused);

                if (not result)
                    return std::nullopt;

                shape.result = *result;

                for (size_t i = 0; i < spec.params.size(); ++i)
                {
                    bool variadic = false;
                    const bool last = i + 1 == spec.params.size();
                    auto parameter = SpecParser(spec.params[i].type, shape.variables).parseWhole(last, &variadic);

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
                        if (auto shape = parseSpec(spec))
                            parsed.push_back(std::move(*shape));
                    }
                }

                return parsed;
            }
        }
    }
}
