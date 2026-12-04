#pragma once

/**
 * @file native_spec_check.h
 * @brief The test mode of the native specs: each declared native called on arguments made from its
 * spec's types, and what it did held against what the spec says it does (spec "The test mode").
 *
 * Only the test build links it. Nothing in a normal compile or run checks a spec.
 */

#include "Compiler/vm.h"
#include "Compiler/native_spec.h"

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        // One line per broken claim, "<name> spec <i>: <what>", none when the native holds its specs.
        // Each spec is called on 20 argument sets made from `seed`; each overload beside the general
        // function on the same arguments. What cannot be tested (Pure, Outside, RunsScripts) goes to
        // `notes`, "<name> spec <i>: Pure trusted, not tested", when given, and so does what each spec
        // was run on: "<name> spec <i>: ran R of S sets made from its types, T threw, U counts unread".
        //
        // DuringCall is held two ways: the function's count is back where it was once the call returns
        // (kept with a retain), and a second call of the native, on a set of its own, does not call the
        // function the first was given (kept without one)
        std::vector<std::string> checkNative(VM& vm, const std::string& name, NativeFn fn, const NativeDeclaration& d, uint32_t seed, std::vector<std::string>* notes = nullptr);

        // The same on arguments written by hand (a native that must not be given any string, such as a
        // path): each set is held against the first spec it fits, and its overloads' when it fits
        // theirs. The sets are the check's: it releases them
        std::vector<std::string> checkNativeOn(VM& vm, const std::string& name, NativeFn fn, const NativeDeclaration& d, std::vector<std::vector<Value>> argumentSets, std::vector<std::string>* notes = nullptr);

        // checkNative over every declared native of every module of the VM. The modules in `skip` (an ECS,
        // a window, a renderer, input, a side effect) only have their specs parsed
        std::vector<std::string> checkModules(VM& vm, const std::set<std::string>& skip, std::vector<std::string>* notes = nullptr);
    }
}
