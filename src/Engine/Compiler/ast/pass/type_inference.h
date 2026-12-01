#pragma once

/**
 * @file type_inference.h
 * @brief AST pass: a `native fun` types fully, or the program does not compile (typed natives design,
 *        section 3).
 *
 * Each `native fun` of the file is typed with its parameters' specifiers (analysis/typer.h), and so is
 * every function it reaches. Anything the C++ could not be written for refuses the compile, saying
 * where and what to do: a value of more than one type or of none known ("give it a specifier"), a
 * closure, `this`, a call of a value, a call of what cannot be compiled, a native with no signature,
 * recursion without a return type, a write into a typed list of another type.
 *
 * It changes nothing in the program. A file without a `native fun` costs nothing: it is not read
 * further. A module is compiled with its own run of the passes, which checks its own.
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
