#include "stdafx.h"

#include "program_consts.h"

#include "ast_analysis.h"
#include "program_view.h"

#include "Compiler/vm.h"
#include "logger.h"

#include <vector>

namespace pg
{
    namespace
    {
        const char* DOM = "ProgramConsts";

        std::vector<std::string> constexprsOf(const std::vector<std::vector<StatementPtr>>& files)
        {
            std::vector<std::string> names;

            for (const auto& file : files)
            {
                for (const auto& s : file)
                {
                    if (s and s->kind() == AstKind::VariableStatement and std::static_pointer_cast<VariableStatement>(s)->isConstexpr)
                        names.push_back(std::static_pointer_cast<VariableStatement>(s)->name.text);
                }
            }

            return names;
        }

        // A mark found by the analysis, on the expression of a parse it is about
        void mark(const ExprPtr& e, const ast::ProgramEffects::Marks& m)
        {
            switch (e->kind())
            {
                case AstKind::Get: std::static_pointer_cast<Get>(e)->instanceClasses = m.instanceClasses; break;
                case AstKind::IndexGet: std::static_pointer_cast<IndexGet>(e)->inRange = m.inRange; break;
                case AstKind::Set: std::static_pointer_cast<Set>(e)->targetClasses = m.targetClasses; break;
                case AstKind::IndexSet: std::static_pointer_cast<IndexSet>(e)->targetClasses = m.targetClasses; break;
                case AstKind::CallExpression: std::static_pointer_cast<CallExpression>(e)->fieldWrites = m.fieldWrites; break;
                default: break;
            }
        }

        // Every expression of the statements, functions and classes included, in the order of a walk
        std::vector<ExprPtr> expressionsOf(const std::vector<StatementPtr>& statements)
        {
            std::vector<ExprPtr> out;

            for (const auto& s : statements)
                ast::eachExpr(s, [&out](const ExprPtr& e) { out.push_back(e); }, true);

            return out;
        }

        // The same expression in two parses of a source: of the same kind, or the caller of a list's method call
        // ListMethodsPass rewrote in one (`xs.push(x)`, `__push(xs, x)`: the same walk but for the caller)
        bool sameExpression(const std::vector<ExprPtr>& analyzed, const std::vector<ExprPtr>& own, size_t i)
        {
            if (analyzed[i]->kind() == own[i]->kind())
                return true;

            if (i == 0 or analyzed[i]->kind() != AstKind::Get or own[i]->kind() != AstKind::Var or analyzed[i - 1]->kind() != AstKind::CallExpression)
                return false;

            const auto call = std::static_pointer_cast<CallExpression>(analyzed[i - 1]);
            const auto method = std::static_pointer_cast<Get>(analyzed[i]);

            return call->caller == analyzed[i] and std::static_pointer_cast<Var>(own[i])->name.text == ast::analysis::listNativeName(method->name.text);
        }

        // What the analysis found of a file of the program, marked on a parse of it (the file itself for the script):
        // the two walked in step. One expression not the same and the parse is not what was analyzed: nothing is
        // marked. The number of expressions marked, -1 when they do not line up
        long markParse(const ast::ProgramEffects& effects, size_t file, const std::vector<StatementPtr>& own)
        {
            const std::vector<ExprPtr> analyzed = expressionsOf(effects.statementsOf(file));
            const std::vector<ExprPtr> mine = expressionsOf(own);

            if (analyzed.size() != mine.size())
                return -1;

            for (size_t i = 0; i < analyzed.size(); ++i)
            {
                if (not sameExpression(analyzed, mine, i))
                    return -1;
            }

            long marked = 0;

            for (size_t i = 0; i < analyzed.size(); ++i)
            {
                if (const auto* m = effects.marksOf(analyzed[i].get()))
                {
                    mark(mine[i], *m);
                    ++marked;
                }
            }

            return marked;
        }
    }

    bool ProgramConstsPass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        // The whole program: the script compiled (outermost) and every module it imports. A module
        // compiled while it is (deeper) belongs to that program
        const bool script = not vm or vm->astCompileDepth <= 1;

        if (script)
        {
            effects = ast::ProgramEffects();

            const ast::ProgramFiles files = ast::readProgramFiles(vm, statements);

            std::vector<std::string> declared = constexprsOf(files.files);

            // Optimizations off, it is here for the constexprs alone
            enabled = (everything and (not vm or vm->enableOptimizations)) or not declared.empty();
            analyzed = enabled and files.complete;

            if (analyzed)
                analyzed = effects.analyze(files.files, files.imports, files.origins, ast::analysis::NativeFacts(vm));

            // At O3 what it found of each expression is marked on it, for the passes after
            marking = analyzed and everything and (not vm or vm->enableOptimizations);

            if (marking)
                effects.findMarks();

            if (not analyzed)
            {
                const std::string why = not files.complete ? "the whole program cannot be read (a module with only a .pgc, or an import below the top level of a file)" : effects.refusal();

                for (const auto& name : declared)
                    errors.push_back("constexpr `" + name + "` cannot be proved: " + why);
            }
            else
            {
                for (const auto& problem : effects.constexprProblems())
                    errors.push_back(problem.message);
            }
        }

        if (not enabled)
            return false;

        // By index, the empty statements of the parser left aside
        std::vector<StatementPtr> all, own;

        for (; not statements.empty(); statements.pop())
        {
            all.push_back(statements.front());

            if (all.back())
                own.push_back(all.back());
        }

        // A file nothing was decided for gets the plain walk's fills, what RunOncePass joins without
        // the analysis: it joins none itself here (RunOncePass::fills)
        int file = analyzed ? (script ? 0 : effects.fileOf(own)) : ast::ProgramEffects::NoFile;

        if (analyzed and file == ast::ProgramEffects::TwinFiles)
            LOG_INFO(DOM, "A module two files of the program could be: it gets the plain fills");
        else if (analyzed and file == ast::ProgramEffects::NoFile)
            LOG_ERROR(DOM, "A module does not line up with the file analyzed: it gets the plain fills");
        else if (analyzed and not effects.decided(static_cast<size_t>(file)))
            file = ast::ProgramEffects::TwinFiles;

        if (marking and file >= 0)
        {
            const long marked = markParse(effects, static_cast<size_t>(file), own);

            if (marked < 0)
                LOG_INFO(DOM, "A module's expressions do not line up with the file analyzed: nothing marked");
            else
                LOG_INFO(DOM, "Marked " << marked << " expressions");
        }

        const bool plain = file < 0;
        const std::vector<ast::Join> joins = plain ? ast::plainJoins(own) : effects.joinsInFile(static_cast<size_t>(file));

        bool changed = false;
        size_t inferred = 0;
        size_t joined = 0;

        size_t index = 0;

        for (const auto& s : all)
        {
            if (not s)
            {
                statements.push(s);
                continue;
            }

            const ast::Join& join = joins[index++];

            // A var found to be as good as a const is one
            if (not plain and s->kind() == AstKind::VariableStatement)
            {
                auto v = std::static_pointer_cast<VariableStatement>(s);

                if (not v->isConst and v->expr and effects.inferredConsts().count(v->name.text))
                {
                    v->isConst = true;
                    v->inferredConst = true;
                    changed = true;
                    ++inferred;
                }

                v->proven = v->isConstexpr and errors.empty() and analyzed;
            }

            if (join.joined)
            {
                std::static_pointer_cast<VariableStatement>(own[join.target])->keptFills.push_back(s);
                changed = true;
                ++joined;
                continue;
            }

            statements.push(s);
        }

        LOG_INFO(DOM, inferred << " vars made consts, joined " << joined << " statements to their const" << (plain ? " (plain fills)" : ""));

        return changed;
    }

    std::vector<std::string> ProgramConstsPass::takeErrors()
    {
        std::vector<std::string> taken;
        taken.swap(errors);
        return taken;
    }

    std::string ProgramConstsPass::factsAboutIdentifiers(const std::set<std::string>& identifiers) const
    {
        // What its choices for a module came to
        return analyzed ? effects.factsOf(identifiers) : "unread";
    }
}
