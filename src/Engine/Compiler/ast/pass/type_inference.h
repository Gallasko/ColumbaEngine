#pragma once

/**
 * @file type_inference.h
 * @brief AST pass: requires every `native fun` to be fully typed; otherwise compilation fails (typed
 *        natives design, section 3).
 *
 * Starting from each `native fun`'s parameter annotations, the pass infers types through its body and
 * every function it calls (analysis/typer.h). It rejects anything the AOT emitter cannot translate to
 * C++, with an error giving the location and a fix: ambiguous or unknown types ("give it a
 * specifier"), closures, `this`, indirect calls, calls to functions that cannot be compiled, natives
 * without a signature, recursion without a declared return type, and writes of the wrong element type
 * into a typed list.
 *
 * The pass only checks; it does not modify the AST. Files with no `native fun` are skipped right away.
 * Imported modules run their own pass pipeline, so each module is checked separately.
 */

#include "../ast_pass.h"

#include <memory>
#include <string>
#include <vector>

namespace pg
{
    namespace ast
    {
        struct ProgramView;

        namespace analysis
        {
            class ProgramTypes;
        }
    }

    class TypeInferencePass : public AstPass
    {
    public:
        TypeInferencePass();
        ~TypeInferencePass() override;

        std::string getName() const override { return "TypeInference"; }

        // What a native fun means rests on it: at every level
        bool required() const override { return true; }

        bool runPass(VM* vm, std::queue<StatementPtr>& statements) override;

        std::vector<std::string> takeErrors() override;

        // The last run's types, nullptr when the file had no native fun
        const ast::analysis::ProgramTypes* types() const { return programTypes.get(); }

    private:
        std::unique_ptr<ast::analysis::ProgramTypes> programTypes;
        std::queue<StatementPtr> typedStatements;  // Kept alive: the types point into them
        std::vector<std::string> errors;
    };
}
