#include "typespec.h"

#include <cctype>
#include <mutex>
#include <unordered_map>

namespace pg
{
    std::string TypeSpec::text() const
    {
        std::string out;

        switch (kind)
        {
            case Kind::Int:    out = "int"; break;
            case Kind::Float:  out = "float"; break;
            case Kind::Bool:   out = "bool"; break;
            case Kind::String: out = "string"; break;
            case Kind::Any:    return "any";  // any? is any: it takes none already
            case Kind::List:   out = "[" + element->text() + "]"; break;
            case Kind::Table:  out = "{" + element->text() + "}"; break;
        }

        return optional ? out + "?" : out;
    }

    int TypeSpec::depth() const
    {
        return element ? 1 + element->depth() : 0;
    }

    namespace
    {
        // A recursive descent over the characters, spaces skipped
        struct TypeTextParser
        {
            explicit TypeTextParser(const std::string& text) : text(text) {}

            const std::string& text;
            size_t at = 0;
            std::string error;

            void skipSpaces()
            {
                while (at < text.size() and (text[at] == ' ' or text[at] == '\t'))
                    ++at;
            }

            bool take(char c)
            {
                skipSpaces();

                if (at < text.size() and text[at] == c)
                {
                    ++at;
                    return true;
                }

                return false;
            }

            TypeSpecPtr fail(const std::string& message)
            {
                if (error.empty())
                    error = message;

                return nullptr;
            }

            TypeSpecPtr type()
            {
                auto spec = std::make_shared<TypeSpec>();

                skipSpaces();

                if (take('[') or take('{'))
                {
                    const char close = text[at - 1] == '[' ? ']' : '}';

                    spec->kind = close == ']' ? TypeSpec::Kind::List : TypeSpec::Kind::Table;
                    spec->element = type();

                    if (not spec->element)
                        return nullptr;

                    if (not take(close))
                        return fail("a type is expected");
                }
                else
                {
                    const size_t start = at;

                    while (at < text.size() and (std::isalnum(static_cast<unsigned char>(text[at])) or text[at] == '_'))
                        ++at;

                    const std::string name = text.substr(start, at - start);

                    if (name.empty())
                        return fail("a type is expected");

                    if (name == "int")         spec->kind = TypeSpec::Kind::Int;
                    else if (name == "float")  spec->kind = TypeSpec::Kind::Float;
                    else if (name == "bool")   spec->kind = TypeSpec::Kind::Bool;
                    else if (name == "string") spec->kind = TypeSpec::Kind::String;
                    else if (name == "any")    spec->kind = TypeSpec::Kind::Any;
                    else
                        return fail("unknown type '" + name + "'");
                }

                if (take('?') and spec->kind != TypeSpec::Kind::Any)
                    spec->optional = true;

                return spec;
            }
        };
    }

    TypeSpecPtr parseTypeText(const std::string& text, std::string* error)
    {
        TypeTextParser parser(text);

        TypeSpecPtr spec = parser.type();

        parser.skipSpaces();

        if (spec and parser.at != text.size())
            spec = parser.fail("a type is expected");

        if (spec and spec->depth() > 2)
        {
            std::string compact;

            for (char c : text)
                if (c != ' ' and c != '\t')
                    compact += c;

            spec = parser.fail("types nest at most two levels: " + compact);
        }

        if (not spec and error)
            *error = parser.error;

        return spec;
    }

    const TypeSpec* internType(const std::string& canonicalText)
    {
        static std::mutex lock;
        static std::unordered_map<std::string, TypeSpecPtr> interned;

        std::lock_guard<std::mutex> guard(lock);

        auto it = interned.find(canonicalText);

        if (it != interned.end())
            return it->second.get();

        TypeSpecPtr spec = parseTypeText(canonicalText);

        if (not spec)
            return nullptr;

        interned.emplace(canonicalText, spec);

        return spec.get();
    }
}
