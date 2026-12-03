#pragma once

#include "Compiler/native_spec.h"

#include <map>
#include <string>

namespace pg
{
    // The declarations of the natives every VM has, by name: the algorithm, string, math, random and file
    // modules and the `__` builtins, for the analyses that run with no VM
    struct NativeSpecTable : std::map<std::string, NativeDeclaration>
    {
        // nullptr when the name has no declaration
        const NativeDeclaration* lookup(const std::string& name) const;
    };

    // Built once, on first use
    const NativeSpecTable& baseNativeSpecs();
}
