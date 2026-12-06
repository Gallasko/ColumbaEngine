#pragma once

/**
 * @file vm_messages.h
 * @brief The texts of the VM's own errors that the C++ of a native fun raises too (aot_runtime.h): built
 * here once, so the two cannot drift.
 */

#include <string>

namespace pg
{
    // "Expected 2 arguments but got: 3.": a function given another count of arguments than it takes
    inline std::string arityMessage(int expected, int given)
    {
        return "Expected " + std::to_string(expected) + " arguments but got: " + std::to_string(given) + ".";
    }

    // "cannot convert none to int": a specifier given none (VM::convertValue), a typed native fun falling
    // off its end
    inline std::string cannotConvertNone(const std::string& to)
    {
        return "cannot convert none to " + to;
    }
}
