#include "stdafx.h"

#include "native_overloads.h"

#include "ast_analysis.h"
#include "program_view.h"

#include "Compiler/ast/analysis/native_facts.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/vm.h"
#include "Files/filemanager.h"
#include "logger.h"

#include <algorithm>
#include <map>
#include <vector>

namespace pg
{
    namespace
    {
        const char* DOM = "NativeOverloads";

        // A name called, as `name(...)`; "" for a call of anything else
        std::string calledName(const CallExpression& c)
        {
            return ast::varName(c.caller);
        }

        // As CParser::parseImportFile finds a module beside the file compiled: a file of that name is
        // imported before a native module of it
        bool importsAFile(const VM* vm, const std::string& name)
        {
            std::string baseDir;
            const size_t slash = vm->currentFileName.find_last_of("/\\");

            if (slash != std::string::npos)
                baseDir = vm->currentFileName.substr(0, slash + 1);

            std::string fileName = name;

            if (fileName.find(".pg") == std::string::npos)
                fileName += ".pg";

            const std::string fullPath = baseDir + fileName;

            return UniversalFileAccessor::exists(fullPath) or UniversalFileAccessor::exists(fullPath + "c") or UniversalFileAccessor::exists(fullPath + ".pgc");
        }

        // The native modules the file imports flat at its top level, in order (an `as` import binds a table, no name)
        std::vector<std::string> nativeImports(const VM* vm, const std::queue<StatementPtr>& statements)
        {
            std::vector<std::string> out;

            for (const auto& s : ast::listOf(statements))
            {
                if (not s or s->kind() != AstKind::ImportStatement)
                    continue;

                auto import = std::static_pointer_cast<ImportStatement>(s);

                if (import->importName)
                    continue;

                for (const auto& module : ast::listOf(import->imports))
                {
                    std::string name = module->getName();

                    if (name.size() >= 2 and name.front() == '"' and name.back() == '"')
                        name = name.substr(1, name.size() - 2);

                    if (vm->hasNativeModule(name) and not importsAFile(vm, name))
                        out.push_back(name);
                }
            }

            return out;
        }

        // Whether compiling the file may compile another below it: a top-level import of a file (or of what
        // is no native module), or an import anywhere below the top level
        bool importsAFileModule(const VM* vm, const std::queue<StatementPtr>& statements)
        {
            for (const auto& s : ast::listOf(statements))
            {
                if (not s)
                    continue;

                if (s->kind() != AstKind::ImportStatement)
                {
                    if (ast::holdsStatement(s, AstKind::ImportStatement, ast::Reach::IntoFunctions))
                        return true;

                    continue;
                }

                for (const auto& module : ast::listOf(std::static_pointer_cast<ImportStatement>(s)->imports))
                {
                    std::string name = module->getName();

                    if (name.size() >= 2 and name.front() == '"' and name.back() == '"')
                        name = name.substr(1, name.size() - 2);

                    if (not vm->hasNativeModule(name) or importsAFile(vm, name))
                        return true;
                }
            }

            return false;
        }

        // A global that is the native defined with these overloads, each overload's hidden name still
        // holding its own: no script wrote any of them since (VM::holdsInstalledNative)
        const NativeDeclaration* installedWithOverloads(const VM* vm, const std::string& name)
        {
            const NativeDeclaration* declaration = vm->nativeDeclarationOf(name);

            if (not declaration or declaration->overloads.empty() or not vm->holdsInstalledNative(name))
                return nullptr;

            for (const auto& overload : declaration->overloads)
            {
                if (not vm->holdsInstalledNative(overload.hiddenName))
                    return nullptr;
            }

            return declaration;
        }

        // The declaration a call of the name reaches with its overloads, nullptr when the call may reach
        // anything else: a global that is not the native defined with them (a script's value, one written
        // over it), or no global yet and no module imported here that exports it with them. The first
        // module imported defines the name
        const NativeDeclaration* overloadedDeclaration(const VM* vm, const std::string& name, const std::vector<std::string>& imports)
        {
            if (not IS_UNDEFINED(vm->findGlobal(name)))
                return installedWithOverloads(vm, name);

            for (const auto& module : imports)
            {
                const auto& data = vm->nativeModules.at(module);

                if (not data.functions.count(name))
                    continue;

                const auto declaration = data.declarations.find(name);

                if (declaration == data.declarations.end() or declaration->second.overloads.empty())
                    return nullptr;

                // The import defines no name already defined: a hidden name a script wrote keeps its value
                for (const auto& overload : declaration->second.overloads)
                {
                    if (not IS_UNDEFINED(vm->findGlobal(overload.hiddenName)) and not vm->holdsInstalledNative(overload.hiddenName))
                        return nullptr;
                }

                return &declaration->second;
            }

            return nullptr;
        }

        // The program as the typer reads it for a module compiled below the script: its own files'
        // functions, and every name the rest of the program defines or writes taken as unknown. What it
        // proves then rests on the module's sources and on which names the program owns
        // (factsAboutIdentifiers), not on the bodies of the program's other functions
        ast::ProgramView moduleView(VM* vm, const std::queue<StatementPtr>& statements, const ast::ProgramView& whole)
        {
            ast::ProgramView view = ast::readProgram(vm, statements);

            view.complete = view.complete and whole.complete;
            view.poisoned.insert(whole.poisoned.begin(), whole.poisoned.end());
            view.classes.insert(whole.classes.begin(), whole.classes.end());

            for (const auto& [name, count] : whole.defined)
            {
                if (view.defined.count(name))
                    view.defined[name] = std::max(view.defined[name], count);
                else
                    view.poisoned.insert(name);
            }

            return view;
        }

        // The overload one of whose shapes takes these arguments as proved: its index, -1 when none
        int overloadFor(const NativeDeclaration& declaration, const std::vector<ast::analysis::Type>& given)
        {
            for (size_t i = 0; i < declaration.overloads.size(); ++i)
            {
                for (const auto& spec : declaration.overloads[i].specs)
                {
                    const auto shape = ast::analysis::parseSpec(spec);

                    if (not shape or shape->variadic or shape->parameters.size() != given.size())
                        continue;

                    bool fits = true;

                    for (size_t k = 0; k < given.size() and fits; ++k)
                        fits = ast::analysis::ProgramTypes::argumentFits(shape->parameters[k], given[k]);

                    if (fits)
                        return static_cast<int>(i);
                }
            }

            return -1;
        }
    }

    NativeOverloadsPass::NativeOverloadsPass() = default;

    NativeOverloadsPass::~NativeOverloadsPass() = default;

    bool NativeOverloadsPass::runPass(VM* vm, std::queue<StatementPtr>& statements)
    {
        rewritten = 0;
        typed = 0;

        if (not vm)
            return false;

        lastVm = vm;

        // The whole program: the script compiled (outermost) and every module it imports. A module
        // compiled while it is (deeper) belongs to that program
        const bool script = vm->astCompileDepth <= 1;

        if (script or not program)
        {
            program.reset();
            overloaded.clear();

            for (const auto& [name, declaration] : vm->globalDeclarations)
            {
                if (not declaration.overloads.empty())
                    overloaded.insert(name);
            }

            for (const auto& [module, data] : vm->nativeModules)
            {
                for (const auto& [name, declaration] : data.declarations)
                {
                    if (not declaration.overloads.empty())
                        overloaded.insert(name);
                }
            }

            // A VM with no overload has nothing to read the program for
            if (overloaded.empty())
                return false;
        }

        // The top-level functions calling an overloaded name, in order
        std::vector<std::shared_ptr<FunctionStatement>> candidates;

        for (const auto& s : ast::listOf(statements))
        {
            if (not s or s->kind() != AstKind::FunctionStatement)
                continue;

            auto f = std::static_pointer_cast<FunctionStatement>(s);
            bool calls = false;

            ast::eachExpr(f->body, [&](const ExprPtr& e) {
                calls = calls or (e->kind() == AstKind::CallExpression and overloaded.count(calledName(*std::static_pointer_cast<CallExpression>(e))));
            }, true);

            if (calls)
                candidates.push_back(f);
        }

        // Read for the script when it or a module it compiles may need it: a script that calls none and
        // imports no file is not read
        if (script and (not candidates.empty() or importsAFileModule(vm, statements)))
            program = std::make_shared<const ast::ProgramView>(ast::readProgram(vm, statements));
        else if (not program and not candidates.empty())
            program = std::make_shared<const ast::ProgramView>(ast::readProgram(vm, statements));

        // A module read as bytecode only could define the name
        if (candidates.empty() or not program or not program->complete)
            return false;

        // The names called here that reach a native with overloads, and the functions holding a call of one
        const std::vector<std::string> imports = nativeImports(vm, statements);
        std::map<std::string, const NativeDeclaration*> reachable;
        std::vector<std::shared_ptr<FunctionStatement>> holders;

        for (const auto& f : candidates)
        {
            bool holds = false;

            ast::eachExpr(f->body, [&](const ExprPtr& e) {
                if (e->kind() != AstKind::CallExpression)
                    return;

                const std::string name = calledName(*std::static_pointer_cast<CallExpression>(e));

                if (not overloaded.count(name) or program->defined.count(name) or program->poisoned.count(name))
                    return;

                auto known = reachable.find(name);

                if (known == reachable.end())
                {
                    const NativeDeclaration* declaration = overloadedDeclaration(vm, name, imports);

                    // A hidden name the program defines or writes: a call rewritten to it would run the
                    // program's value, whatever the global holds while this compiles
                    if (declaration)
                    {
                        for (const auto& overload : declaration->overloads)
                        {
                            if (program->defined.count(overload.hiddenName) or program->poisoned.count(overload.hiddenName))
                                declaration = nullptr;
                        }
                    }

                    known = reachable.emplace(name, declaration).first;
                }

                holds = holds or known->second != nullptr;
            }, true);

            if (holds)
                holders.push_back(f);
        }

        if (holders.empty())
            return false;

        const ast::ProgramView view = script ? *program : moduleView(vm, statements, *program);

        if (not view.complete)
            return false;

        ast::analysis::ProgramTypes types(vm, view, &statements);
        ++typed;

        for (const auto& f : holders)
        {
            // Typed alone: what it proves of its own values holds whoever calls it
            const auto& facts = types.typeOf(*f, {});

            // It reads entries of a list it does not hold as its own: a value read may be anything, and
            // may be in any list of its own by now
            if (facts.readsForeign)
                continue;

            std::map<const CallExpression*, const ast::analysis::CallFact*> callFacts;

            for (const auto& c : facts.calls)
                callFacts[c.call] = &c;

            ast::eachExpr(f->body, [&](const ExprPtr& e) {
                if (e->kind() != AstKind::CallExpression)
                    return;

                auto c = std::static_pointer_cast<CallExpression>(e);
                const std::string name = calledName(*c);
                const auto declaration = reachable.find(name);

                if (declaration == reachable.end() or not declaration->second)
                    return;

                // The typer took it for the native: no local of that name where it stands. A call it did
                // not type (a lambda's body, code no path reaches) has no fact
                const auto fact = callFacts.find(c.get());

                if (fact == callFacts.end() or (fact->second->target != ast::analysis::CallFact::Target::Native
                                            and fact->second->target != ast::analysis::CallFact::Target::ListNative))
                    return;

                std::vector<ast::analysis::Type> given;

                for (const auto& a : ast::listOf(c->args))
                {
                    const auto type = facts.expressions.find(a.get());

                    // A list or table this function does not hold by its own sites at every level (a
                    // specifier's, a parameter's) may be written where it does not follow
                    if (type == facts.expressions.end() or facts.foreign.count(a.get()))
                        return;

                    given.push_back(type->second);
                }

                const int index = overloadFor(*declaration->second, given);

                if (index < 0)
                    return;

                Token token = std::static_pointer_cast<Var>(c->caller)->name;
                token.text = declaration->second->overloads[static_cast<size_t>(index)].hiddenName;
                c->caller = std::make_shared<Var>(token);

                ++rewritten;
            }, true);
        }

        LOG_INFO(DOM, "Rewrote " << rewritten << " calls to an overload");

        return rewritten > 0;
    }

    std::string NativeOverloadsPass::factsAboutIdentifiers(const std::set<std::string>& identifiers) const
    {
        // A module that names no overloaded native is left as it is
        bool names = false;

        for (const auto& name : overloaded)
            names = names or identifiers.count(name);

        if (not names or not program or not lastVm)
            return "";

        // What a rewrite in it rests on besides its sources: whether the program could be read, which
        // of its names the program defines (how often) or writes, which overloaded names are globals of
        // something else (the host's own, a value a script wrote over the native, an overload's hidden
        // name written). Whether such a name is a global of the native is not told: the
        // module's own import makes it one while it compiles, after it was looked for. A module compiled
        // where another file's import made it one keeps the overload where it reaches no import of its
        // own, and fails on the overload's name rather than on the name
        std::string facts = program->complete ? "complete;" : "incomplete;";

        for (const auto& name : identifiers)
        {
            const auto defined = program->defined.find(name);

            if (defined != program->defined.end())
                facts += name + "=" + std::to_string(defined->second) + ";";

            if (program->poisoned.count(name))
                facts += name + "~;";

            if (overloaded.count(name) and not IS_UNDEFINED(lastVm->findGlobal(name)) and not installedWithOverloads(lastVm, name))
                facts += name + "!;";

            // A hidden name of its overloads the program owns (a module names the plain name only)
            if (overloaded.count(name))
            {
                const std::string hidden = name + "@";

                for (auto it = program->defined.lower_bound(hidden); it != program->defined.end() and it->first.rfind(hidden, 0) == 0; ++it)
                    facts += it->first + "=;";

                for (auto it = program->poisoned.lower_bound(hidden); it != program->poisoned.end() and it->rfind(hidden, 0) == 0; ++it)
                    facts += *it + "~;";
            }
        }

        return facts;
    }
}
