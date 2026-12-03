#include "stdafx.h"

#include "types.h"

#include "Interpreter/typespec.h"

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            namespace
            {
                // At most two levels of lists and tables: past them, an element is unknown
                Type capped(const Type& t, int levels)
                {
                    if (not t.element)
                        return t;

                    Type out = t;

                    if (levels <= 1)
                    {
                        if (t.element->kinds & (Type::List | Type::Table))
                            out.element = std::make_shared<Type>(Type::of(Type::Unknown));
                    }
                    else
                        out.element = std::make_shared<Type>(capped(*t.element, levels - 1));

                    return out;
                }

                bool sameElement(const std::shared_ptr<const Type>& a, const std::shared_ptr<const Type>& b)
                {
                    if (not a or not b)
                        return not a and not b;

                    return *a == *b;
                }

                std::string trim(const std::string& s)
                {
                    const size_t start = s.find_first_not_of(" \t");

                    if (start == std::string::npos)
                        return "";

                    return s.substr(start, s.find_last_not_of(" \t") - start + 1);
                }

                bool sameFunction(const std::shared_ptr<const FunctionShape>& a, const std::shared_ptr<const FunctionShape>& b)
                {
                    if (not a or not b)
                        return not a and not b;

                    return *a == *b;
                }

                // Inside a function type unknown reads as the specifier's own word
                std::string shapeText(const Type& t)
                {
                    return t.kinds == Type::Unknown ? "any" : t.text();
                }

                std::optional<Type> typeOfText(const std::string& text)
                {
                    if (text == "none")
                        return Type::of(Type::None);

                    TypeSpecPtr spec = parseTypeText(text);

                    if (not spec)
                        return std::nullopt;

                    return Type::fromSpec(*spec);
                }
            }

            Type Type::of(uint16_t kinds)
            {
                Type t;

                // Unknown is anything, none and every other kind with it
                t.kinds = (kinds & Unknown) ? static_cast<uint16_t>(Unknown) : kinds;
                return t;
            }

            Type Type::listOf(const Type& element)
            {
                Type t = of(List);
                t.element = std::make_shared<Type>(element);
                return t;
            }

            Type Type::tableOf(const Type& element)
            {
                Type t = of(Table);
                t.element = std::make_shared<Type>(element);
                return t;
            }

            Type Type::fromSpec(const TypeSpec& spec)
            {
                Type t;

                switch (spec.kind)
                {
                    case TypeSpec::Kind::Int:    t = of(Int); break;
                    case TypeSpec::Kind::Float:  t = of(Float); break;
                    case TypeSpec::Kind::Bool:   t = of(Bool); break;
                    case TypeSpec::Kind::String: t = of(String); break;
                    case TypeSpec::Kind::Any:    return of(Unknown);
                    case TypeSpec::Kind::List:   t = listOf(fromSpec(*spec.element)); break;
                    case TypeSpec::Kind::Table:  t = tableOf(fromSpec(*spec.element)); break;
                }

                if (spec.optional)
                    t.kinds |= None;

                return t;
            }

            Type Type::join(const Type& other) const
            {
                Type out;
                out.kinds = kinds | other.kinds;

                if (element and other.element)
                    out.element = std::make_shared<Type>(element->join(*other.element));
                else
                    out.element = element ? element : other.element;

                out.sites = sites;
                out.sites.insert(other.sites.begin(), other.sites.end());

                out.variable = variable.empty() ? other.variable : variable;

                // Two different shapes say nothing together
                if (sameFunction(function, other.function))
                    out.function = function;

                // Unknown is anything: none and every other kind with it, no element to say
                if (out.kinds & Unknown)
                {
                    out.kinds = Unknown;
                    out.element = nullptr;
                    out.variable.clear();
                    out.function = nullptr;
                }

                return capped(out, 2);
            }

            Type Type::withoutNone() const
            {
                Type out = *this;
                out.kinds &= static_cast<uint16_t>(~None);
                return out;
            }

            bool Type::operator==(const Type& other) const
            {
                return kinds == other.kinds and sites == other.sites and sameElement(element, other.element)
                    and variable == other.variable and sameFunction(function, other.function);
            }

            bool FunctionShape::operator==(const FunctionShape& other) const
            {
                return variadic == other.variadic and parameters == other.parameters and result == other.result;
            }

            bool Type::isOne() const
            {
                const uint16_t k = kinds & static_cast<uint16_t>(~None);

                if (k == 0 or (k & (k - 1)) != 0 or k == Unknown)
                    return false;

                if ((k & (List | Table)) and element)
                    return element->kinds == 0 or element->isOne() or element->kinds == None;

                return true;
            }

            std::string Type::text() const
            {
                if (kinds == 0)
                    return "nothing";

                if (kinds == None)
                    return "none";

                std::vector<std::string> parts;

                if (kinds & Int)      parts.push_back("int");
                if (kinds & Float)    parts.push_back("float");
                if (kinds & Bool)     parts.push_back("bool");
                if (kinds & String)   parts.push_back("string");
                if (kinds & List)     parts.push_back("[" + (element ? element->text() : std::string("nothing")) + "]");
                if (kinds & Table)    parts.push_back("{" + (element ? element->text() : std::string("nothing")) + "}");
                if (kinds & Function)
                {
                    if (function)
                    {
                        std::string shape = "(";

                        for (size_t i = 0; i < function->parameters.size(); ++i)
                            shape += (i ? "," : "") + shapeText(function->parameters[i]);

                        parts.push_back(shape + (function->variadic ? "...)->" : ")->") + shapeText(function->result));
                    }
                    else
                        parts.push_back("function");
                }

                if (kinds & Unknown)  parts.push_back("unknown");
                if (kinds & Variable) parts.push_back(variable);

                std::string out;

                for (size_t i = 0; i < parts.size(); ++i)
                    out += (i ? "|" : "") + parts[i];

                if (kinds & None)
                    out += parts.size() == 1 ? "?" : "|none";

                return out;
            }

            std::optional<NativeSignature> parseSignature(const std::string& text)
            {
                NativeSignature signature;

                size_t start = 0;

                while (start <= text.size())
                {
                    size_t bar = text.find('|', start);

                    if (bar == std::string::npos)
                        bar = text.size();

                    const std::string overload = trim(text.substr(start, bar - start));
                    const size_t open = overload.find('(');

                    if (open == std::string::npos or overload.empty() or overload.back() != ')')
                        return std::nullopt;

                    NativeSignature::Overload parsed;

                    auto result = typeOfText(trim(overload.substr(0, open)));

                    if (not result)
                        return std::nullopt;

                    parsed.result = *result;

                    const std::string inside = trim(overload.substr(open + 1, overload.size() - open - 2));

                    size_t from = 0;

                    while (not inside.empty() and from <= inside.size())
                    {
                        size_t comma = inside.find(',', from);

                        if (comma == std::string::npos)
                            comma = inside.size();

                        std::string text = trim(inside.substr(from, comma - from));

                        // `T...`: the last parameter repeats
                        if (text.size() > 3 and text.compare(text.size() - 3, 3, "...") == 0)
                        {
                            if (comma != inside.size())
                                return std::nullopt;

                            parsed.variadic = true;
                            text = trim(text.substr(0, text.size() - 3));
                        }

                        auto parameter = typeOfText(text);

                        if (not parameter)
                            return std::nullopt;

                        parsed.parameters.push_back(*parameter);
                        from = comma + 1;
                    }

                    signature.overloads.push_back(std::move(parsed));
                    start = bar + 1;
                }

                return signature;
            }
        }
    }
}
