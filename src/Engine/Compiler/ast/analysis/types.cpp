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
                // At most MaxNesting levels of lists and tables: past them, an element is unknown
                Type capped(const Type& t, int levels)
                {
                    if (not t.element)
                        return t;

                    Type out = t;

                    if (levels <= 1)
                    {
                        if (t.element->kinds & (Type::List | Type::Table))
                            out.element = std::make_shared<Type>(Type::unknown());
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
            }

            Type Type::of(uint16_t kinds)
            {
                Type t;

                // Unknown is anything, none and every other kind with it
                t.kinds = (kinds & Unknown) ? static_cast<uint16_t>(Unknown) : kinds;
                return t;
            }

            Type Type::unknown()
            {
                return of(Unknown);
            }

            Type Type::nothingYet()
            {
                return Type();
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

                return capped(out, MaxNesting);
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
                if (not singleKind())
                    return false;

                if ((kinds & (List | Table)) and element)
                    return element->kinds == 0 or element->isOne() or element->kinds == None;

                return true;
            }

            bool Type::singleKind() const
            {
                const uint16_t k = kinds & static_cast<uint16_t>(~None);

                return k != 0 and (k & (k - 1)) == 0 and k != Unknown;
            }

            bool Type::isListOrNone() const
            {
                return (kinds & List) and not (kinds & ~(List | None));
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
        }
    }
}
