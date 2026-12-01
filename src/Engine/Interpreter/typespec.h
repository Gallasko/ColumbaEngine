#pragma once

/**
 * @file typespec.h
 * @brief A type specifier of PgScript (`name: type`): what it names, its canonical text, its parse.
 *
 * A specifier converts the value where it enters (a parameter, a `var`, a return), see
 * /docs/superpowers/specs/2026-12-01-pgscript-typed-natives-design.md. Its canonical text is how it
 * travels in bytecode: a chunk keeps it among its constant strings, and the decoder turns it back into
 * the one TypeSpec of that text (internType).
 *
 * Grammar: type := base '?'?   base := '[' type ']' | '{' type '}' | name
 *          name := int | float | bool | string | any
 * Lists and tables nest at most two levels: `[[float]]`, never `[[[float]]]`.
 */

#include <cstdint>
#include <memory>
#include <string>

namespace pg
{
    struct TypeSpec
    {
        enum class Kind : uint8_t { Int, Float, Bool, String, Any, List, Table };

        Kind kind = Kind::Any;
        bool optional = false;                    // T?: none converts to it as it is
        std::shared_ptr<const TypeSpec> element;  // List and Table only: what each element is

        // Canonical: "int", "[float]", "{int}?", "[[float]]"
        std::string text() const;

        // 0 for a scalar, 1 for [T], 2 for [[T]]
        int depth() const;
    };

    using TypeSpecPtr = std::shared_ptr<const TypeSpec>;

    // The type a canonical or written text names (spaces ignored), nullptr and `error` set when it
    // names none: "unknown type 'flaot'", "types nest at most two levels: [[[int]]]", "a type is expected"
    TypeSpecPtr parseTypeText(const std::string& text, std::string* error = nullptr);

    // One shared TypeSpec per canonical text for the whole process: VMs on the ECS's threads decode at
    // once, so a mutex guards it. Never freed. nullptr for a text that names no type
    const TypeSpec* internType(const std::string& canonicalText);
}
