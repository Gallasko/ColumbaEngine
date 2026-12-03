#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/native_spec.h"
#include "Compiler/ast/analysis/native_facts.h"
#include "Compiler/ast/analysis/ssa.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/program_view.h"
#include "Compiler/ast/pass/effects.h"
#include "ECS/entitysystem.h"
#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"
#include "Helpers/algorithmmodule.h"
#include "Helpers/base_native_specs.h"

#include "../../mocklogger.h"

#include <map>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <unordered_map>

namespace pg
{
    namespace test
    {
        namespace
        {
            Value returnsSeven(VM*, int, Value*) { return makeIntValue(7); }
            Value returnsNine(VM*, int, Value*) { return makeIntValue(9); }

            class SpecModule : public NativeModule
            {
            public:
                SpecModule()
                {
                    addNativeFunction("twice", returnsSeven, {NativeSpec("int", {Param("int")}, Pure)});
                    addOverload("twice", returnsNine, {NativeSpec("int", {Param("int")})});
                }
            };

            const NativeSpec sortList{
                "<T> [T]",
                {Param("[T]", Reorders | Returned), Param("(T,T)->any?", Reads, CalledWith(elementsOf(0), DuringCall))},
            };
        }

        TEST(NativeSpecRegistration, AModuleDeclarationIsFoundBeforeImport)
        {
            VM vm;
            vm.addNativeModule("t", SpecModule());

            const NativeDeclaration* declaration = vm.nativeDeclarationOf("twice");

            ASSERT_NE(declaration, nullptr);
            EXPECT_EQ(declaration->specs[0].result, "int");
            EXPECT_EQ(declaration->specs[0].flags, static_cast<uint32_t>(Pure));
        }

        TEST(NativeSpecRegistration, AnOverloadIsAGlobalAfterImport)
        {
            VM vm;
            vm.setFrontEnd(ScriptFrontEnd::Ast);
            vm.addNativeModule("t", SpecModule());

            vm.interpretFromText("import \"t\"\n__dprint(twice@0(2))");

            EXPECT_NE(vm.testOutput.find("9"), std::string::npos);
            const NativeDeclaration* declaration = vm.nativeDeclarationOf("twice");
            ASSERT_NE(declaration, nullptr);
            ASSERT_EQ(declaration->overloads.size(), 1u);
            EXPECT_EQ(declaration->overloads[0].hiddenName, "twice@0");
        }

        TEST(NativeSpecRegistration, AHostDefinitionWithoutSpecHidesTheModules)
        {
            VM vm;
            vm.defineNative("twice", returnsNine);
            vm.addNativeModule("t", SpecModule());

            EXPECT_EQ(vm.nativeDeclarationOf("twice"), nullptr);
        }

        TEST(NativeSpecRegistration, RegisteredDeclarationsSurviveReset)
        {
            VM vm;
            vm.registerNative("r", returnsSeven, {NativeSpec("int", {})});

            vm.reset();

            const NativeDeclaration* declaration = vm.nativeDeclarationOf("r");
            ASSERT_NE(declaration, nullptr);
            EXPECT_EQ(declaration->specs[0].result, "int");
        }

        TEST(NativeSpecRegistration, ANativeObjectKeepsItsSpecs)
        {
            VM vm;
            const Value plain = vm.createNativeFunction(returnsSeven);
            const Value withSpec = vm.createNativeFunction(returnsSeven, {NativeSpec("int", {})});
            const Value klass = vm.createClass("K");
            vm.addNativeMethod(klass, "m", returnsSeven, {NativeSpec("float", {})});

            ASSERT_NE(vm.specsOfObject(withSpec), nullptr);
            EXPECT_EQ((*vm.specsOfObject(withSpec))[0].result, "int");
            EXPECT_EQ(vm.specsOfObject(plain), nullptr);

            const Value method = vm.asClass(klass)->methods.at("m");
            ASSERT_NE(vm.specsOfObject(method), nullptr);
            EXPECT_EQ((*vm.specsOfObject(method))[0].result, "float");
        }

        TEST(NativeSpecRegistration, TheSpecHoldsWhatWasWritten)
        {
            ASSERT_EQ(sortList.params.size(), 2u);
            EXPECT_EQ(sortList.params[0].effects, static_cast<uint32_t>(Reorders | Returned));
            EXPECT_EQ(sortList.params[1].calls.with.kind, Source::ElementsOf);
            EXPECT_EQ(sortList.params[1].calls.when, DuringCall);
        }

        TEST(NativeFactsParse, ParsesTheSortList)
        {
            const auto shape = ast::analysis::parseSpec(sortList);

            ASSERT_TRUE(shape.has_value());
            EXPECT_EQ(shape->variables, std::vector<std::string>({"T"}));
            ASSERT_EQ(shape->parameters.size(), 2u);
            EXPECT_EQ(shape->parameters[0].text(), "[T]");
            EXPECT_EQ(shape->parameters[1].text(), "(T,T)->any?");
            EXPECT_EQ(shape->result.text(), "[T]");
            EXPECT_EQ(shape->spec, &sortList);
        }

        TEST(NativeFactsParse, UnionsInsideAParameter)
        {
            const NativeSpec sortTable("[int|string]", {Param("{any}")});
            const auto shape = ast::analysis::parseSpec(sortTable);

            ASSERT_TRUE(shape.has_value());
            EXPECT_EQ(shape->result.text(), "[int|string]");

            const NativeSpec keys("none", {Param("(int|string,int|string)->any?")});
            const auto callback = ast::analysis::parseSpec(keys);

            ASSERT_TRUE(callback.has_value());
            ASSERT_EQ(callback->parameters.size(), 1u);
            EXPECT_EQ(callback->parameters[0].text(), "(int|string,int|string)->any?");
        }

        TEST(NativeFactsParse, VariadicAndNone)
        {
            const NativeSpec print("none", {Param("any...")});
            const auto shape = ast::analysis::parseSpec(print);

            ASSERT_TRUE(shape.has_value());
            EXPECT_TRUE(shape->variadic);
            EXPECT_EQ(shape->result.text(), "none");
        }

        TEST(NativeFactsParse, AnUndeclaredVariableIsRefused)
        {
            EXPECT_FALSE(ast::analysis::parseSpec(NativeSpec("[U]", {Param("[U]")})).has_value());
        }

        TEST(NativeFactsParse, AUnionOfTwoVariablesIsRefused)
        {
            EXPECT_FALSE(ast::analysis::parseSpec(NativeSpec("<T,U> [T|U]", {Param("[T|U]")})).has_value());
            EXPECT_FALSE(ast::analysis::parseSpec(NativeSpec("<T,U> T", {Param("T|[U]")})).has_value());
            EXPECT_TRUE(ast::analysis::parseSpec(NativeSpec("<T> T|int", {Param("T|none")})).has_value());
        }

        TEST(NativeFactsParse, AMalformedSpecIsDroppedSilently)
        {
            VM vm;
            vm.addNativeModule("t", [] {
                class M : public NativeModule
                {
                public:
                    M() { addNativeFunction("half", returnsSeven, {NativeSpec("int", {Param("int")}), NativeSpec("[int", {Param("int")})}); }
                };
                return M();
            }());

            const ast::analysis::NativeFacts facts(&vm);

            testing::internal::CaptureStderr();
            const size_t count = facts.shapes("half").size();
            const std::string err = testing::internal::GetCapturedStderr();

            EXPECT_EQ(count, 1u);
            EXPECT_TRUE(err.empty());
        }

        TEST(NativeFactsParse, NoVmReadsTheBaseTable)
        {
            const ast::analysis::NativeFacts facts(nullptr);

            EXPECT_EQ(facts.declaration("nope"), nullptr);
            EXPECT_TRUE(facts.shapes("nope").empty());
        }

        // ---------------------------------------------------------------------------------------
        // The base natives' specs give again what the analyses' lists said
        // ---------------------------------------------------------------------------------------

        namespace
        {
            using ast::analysis::NativeFacts;
            using ast::analysis::NativeKind;

            // The lists the analyses read before the specs, as they were written (ssa.cpp nativeKind,
            // summaries.cpp makesTable, loop_ownership.cpp, ast_analysis.h isLen)
            const std::unordered_map<std::string, NativeKind> oldNativeKind = {
                // algorithm
                {"contain", NativeKind::Fresh}, {"lookup", NativeKind::Lookup}, {"pick", NativeKind::Lookup},
                {"findBy", NativeKind::Entry}, {"indexBy", NativeKind::IndexBy}, {"copy", NativeKind::Copy},
                {"deepCopy", NativeKind::Fresh},
                {"merge", NativeKind::Merge}, {"toInt", NativeKind::Fresh}, {"toFloat", NativeKind::Fresh},
                {"typeOf", NativeKind::Fresh}, {"len", NativeKind::Fresh}, {"push", NativeKind::Push},
                {"pop", NativeKind::Take}, {"insert", NativeKind::Insert}, {"removeAt", NativeKind::Take},
                // the same, under the names a list's methods are called by (ListMethodsPass)
                {"__len", NativeKind::Fresh}, {"__push", NativeKind::Push}, {"__pop", NativeKind::Take},
                {"__insert", NativeKind::Insert}, {"__removeAt", NativeKind::Take},
                // string
                {"toString", NativeKind::Fresh}, {"strlen", NativeKind::Fresh}, {"split", NativeKind::Fresh},
                {"splitLines", NativeKind::Fresh}, {"startsWith", NativeKind::Fresh}, {"endsWith", NativeKind::Fresh},
                {"contains", NativeKind::Fresh}, {"charAt", NativeKind::Fresh}, {"substring", NativeKind::Fresh},
                {"replace", NativeKind::Fresh}, {"join", NativeKind::Fresh}, {"capitalize", NativeKind::Fresh},
                {"lowerize", NativeKind::Fresh}, {"toLowerCase", NativeKind::Fresh}, {"toUpperCase", NativeKind::Fresh},
                {"trim", NativeKind::Fresh}, {"indexOf", NativeKind::Fresh},
                // math
                {"sqrt", NativeKind::Fresh}, {"abs", NativeKind::Fresh}, {"pow", NativeKind::Fresh}, {"floor", NativeKind::Fresh},
                {"ceil", NativeKind::Fresh}, {"sin", NativeKind::Fresh}, {"cos", NativeKind::Fresh}, {"tan", NativeKind::Fresh},
                {"asin", NativeKind::Fresh}, {"acos", NativeKind::Fresh}, {"atan", NativeKind::Fresh},
            };

            const std::set<std::string> oldMakesTable = {"split", "splitLines", "deepCopy"};

            const std::set<std::string> oldReadOnlyNatives = {
                "len", "__len", "contain", "lookup", "toInt", "toFloat", "typeOf",
                "sqrt", "abs", "pow", "floor", "ceil", "sin", "cos", "tan", "atan2", "asin", "acos", "atan",
                "toString", "strlen", "split", "splitLines", "startsWith", "endsWith", "contains", "charAt",
                "substring", "replace", "join", "capitalize", "lowerize", "toLowerCase", "toUpperCase", "trim", "indexOf",
                "random", "randomRange", "randomInt"
            };

            const std::set<std::string> oldListNatives = {"push", "insert", "pop", "removeAt", "__push", "__insert", "__pop", "__removeAt"};

            const std::set<std::string> oldNoTableNatives = {
                "readFile", "len", "__len", "toInt", "toFloat", "toString", "strlen", "charAt", "substring", "replace", "join",
                "capitalize", "lowerize", "toLowerCase", "toUpperCase", "trim"
            };

            const std::set<std::string> oldIsLen = {"len", "__len"};

            // What the specs give that the lists did not, each with why it holds

            // Pure, and unlisted before
            const std::map<std::string, NativeKind> kindGains = {
                {"atan2", NativeKind::Fresh}, {"log10", NativeKind::Fresh}, {"formatNumber", NativeKind::Fresh},
            };

            // They read their arguments and nothing else of the program's tables, and call no script code
            const std::set<std::string> readOnlyGains = {
                "copy", "deepCopy", "findBy", "pick", "indexBy", "log10", "formatNumber",
                // Outside: a file and the random seed are no table of the program's
                "readFile", "randomSeed",
            };

            // Their result is a number, a bool, a string or none, never a table
            const std::set<std::string> noTableGains = {
                // Pure numeric or string natives
                "typeOf", "sqrt", "abs", "pow", "floor", "ceil", "log10", "sin", "cos", "tan", "atan2", "asin", "acos", "atan",
                "formatNumber", "startsWith", "endsWith", "contains", "indexOf",
                // a bool, though not Pure (a proxy's keys are read behind it)
                "contain",
                // Outside, a number or none
                "random", "randomRange", "randomInt", "randomSeed",
            };

            // A string's length is measured as a list's is
            const std::set<std::string> measuresGains = {"strlen"};

            // Every name a derivation is asked of: those the base table declares and those the old lists name
            std::set<std::string> everyName()
            {
                std::set<std::string> names;

                for (const auto& [name, declaration] : baseNativeSpecs())
                    names.insert(name);

                for (const auto& [name, kind] : oldNativeKind)
                    names.insert(name);

                for (const auto* list : {&oldMakesTable, &oldReadOnlyNatives, &oldListNatives, &oldNoTableNatives, &oldIsLen})
                    names.insert(list->begin(), list->end());

                return names;
            }

            std::set<std::string> joined(std::set<std::string> a, const std::set<std::string>& b)
            {
                a.insert(b.begin(), b.end());
                return a;
            }

            // The names a predicate holds for, against those expected: "" when they are the same
            template <typename Pred>
            std::string differs(const std::set<std::string>& expected, Pred holds)
            {
                std::string out;

                for (const std::string& name : everyName())
                {
                    const bool got = holds(name);

                    if (got != (expected.count(name) > 0))
                        out += (got ? " +" : " -") + name;
                }

                return out;
            }
        }

        TEST(BaseSpecs, DerivedListsMatchTheOldOnes)
        {
            const NativeFacts facts(nullptr);

            std::string kinds;

            for (const std::string& name : everyName())
            {
                const auto old = oldNativeKind.find(name);
                NativeKind expected = old == oldNativeKind.end() ? NativeKind::None : old->second;

                // Every switch on the kind handles both alike
                if (expected == NativeKind::IndexBy)
                    expected = NativeKind::Copy;

                const auto gain = kindGains.find(name);

                if (gain != kindGains.end())
                    expected = gain->second;

                const NativeKind got = facts.kindOf(name);

                if (got != expected)
                    kinds += " " + name + "(" + std::to_string(static_cast<int>(got)) + " not " + std::to_string(static_cast<int>(expected)) + ")";
            }

            EXPECT_EQ(kinds, "") << "kindOf";
            EXPECT_EQ(differs(oldMakesTable, [&](const std::string& n) { return facts.makesTable(n); }), "") << "makesTable";
            EXPECT_EQ(differs(joined(oldReadOnlyNatives, readOnlyGains), [&](const std::string& n) { return facts.readOnly(n); }), "") << "readOnly";
            EXPECT_EQ(differs(oldListNatives, [&](const std::string& n) { return facts.listWriter(n); }), "") << "listWriter";
            EXPECT_EQ(differs(joined(oldNoTableNatives, noTableGains), [&](const std::string& n) { return facts.noTable(n); }), "") << "noTable";
            EXPECT_EQ(differs(joined(oldIsLen, measuresGains), [&](const std::string& n) { return facts.measures(n); }), "") << "measures";

            // The list natives and `len`, a list's methods
            EXPECT_EQ(facts.listWriters(), joined(oldListNatives, oldIsLen));

            // Where push and insert put their value, and what pop and removeAt give
            EXPECT_EQ(facts.storedFrom("push"), 1);
            EXPECT_EQ(facts.storedFrom("__insert"), 2);
            EXPECT_EQ(facts.storedFrom("merge"), -1);
            EXPECT_EQ(differs({"pop", "__pop", "removeAt", "__removeAt", "findBy"}, [&](const std::string& n) { return facts.returnsEntry(n); }), "");
        }

        TEST(BaseSpecs, EveryBaseSpecParses)
        {
            // Every native the old lists name is declared
            EXPECT_FALSE(baseNativeSpecs().empty());
            EXPECT_EQ(differs({}, [](const std::string& n) { return baseNativeSpecs().lookup(n) == nullptr; }), "");

            // And those the method-inline proof reads
            for (const char* name : {"sort", "readFile", "formatNumber", "log10", "random", "randomRange", "randomInt", "randomSeed"})
                EXPECT_NE(baseNativeSpecs().lookup(name), nullptr) << name;

            for (const auto& [name, declaration] : baseNativeSpecs())
            {
                EXPECT_FALSE(declaration.specs.empty()) << name;

                for (const NativeSpec& spec : declaration.specs)
                    EXPECT_TRUE(ast::analysis::parseSpec(spec).has_value()) << name << ": " << spec.result;

                for (const NativeOverload& overload : declaration.overloads)
                    for (const NativeSpec& spec : overload.specs)
                        EXPECT_TRUE(ast::analysis::parseSpec(spec).has_value()) << overload.hiddenName << ": " << spec.result;
            }
        }

        TEST(BaseSpecs, SortHasTwoShapesAndNoKind)
        {
            const NativeFacts facts(nullptr);
            const auto& shapes = facts.shapes("sort");

            ASSERT_EQ(shapes.size(), 2u);
            EXPECT_EQ(shapes[0].variables, std::vector<std::string>({"T"}));
            EXPECT_EQ(shapes[0].parameters[0].text(), "[T]");
            EXPECT_EQ(shapes[0].parameters[1].text(), "(T,T)->any?");
            EXPECT_EQ(shapes[0].result.text(), "[T]");
            EXPECT_EQ(shapes[0].spec->params[1].calls.with.kind, Source::ElementsOf);
            EXPECT_EQ(shapes[1].parameters[0].text(), "{unknown}");
            EXPECT_EQ(shapes[1].result.text(), "[int|string]");
            EXPECT_EQ(shapes[1].spec->params[1].calls.with.kind, Source::KeysOf);
            EXPECT_EQ(shapes[0].spec->result, AlgorithmModule::sortList.result);

            // Reorders and CalledWith are outside the old vocabulary: an unknown call, as before
            EXPECT_EQ(facts.kindOf("sort"), NativeKind::None);
            EXPECT_FALSE(facts.readOnly("sort"));
            EXPECT_FALSE(facts.listWriter("sort"));

            EXPECT_EQ(facts.kindOf("push"), NativeKind::Push);
            EXPECT_EQ(facts.kindOf("atan2"), NativeKind::Fresh);
        }

        TEST(BaseSpecs, PrintIsDeclaredOutside)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            const NativeFacts facts(&vm);
            const auto& shapes = facts.shapes("print");

            ASSERT_EQ(shapes.size(), 1u);
            EXPECT_TRUE(shapes[0].variadic);
            EXPECT_EQ(shapes[0].result.text(), "none");
            EXPECT_EQ(shapes[0].spec->flags, static_cast<uint32_t>(Outside));
            EXPECT_EQ(facts.kindOf("print"), NativeKind::None);
        }

        namespace
        {
            using ast::analysis::BodyIR;
            using ast::analysis::Locations;
            using ast::analysis::Op;

            // The top-level statements of a source
            std::vector<StatementPtr> parsedSource(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                std::vector<StatementPtr> out;

                for (; not statements.empty(); statements.pop())
                {
                    if (statements.front())
                        out.push_back(statements.front());
                }

                return out;
            }

            // The ops of a body's nodes named `name`
            std::vector<Op> opsNamed(const BodyIR& body, const std::string& name)
            {
                std::vector<Op> out;

                for (const auto& n : body.nodes)
                {
                    if (n.name == name)
                        out.push_back(n.op);
                }

                return out;
            }
        }

        TEST(NativeFactsUse, ADeclaredNativeIsFollowedByItsSpec)
        {
            const NativeFacts natives(nullptr);
            auto statements = parsedSource("fun f(v)\n{\n    push(v, 1)\n}\n");
            ASSERT_EQ(statements.size(), 1u);

            Locations locs;
            const BodyIR ir = ast::analysis::buildFunction(*std::static_pointer_cast<FunctionStatement>(statements[0]), locs,
                                                            [](const std::string&) { return true; }, natives);

            // What the name table gave push: a native call that puts its second into its first
            EXPECT_EQ(ir.dump(), "%0 = param 0\n%1 = const 1\n%2 = native push %0 %1\nstore %0 * %1\n");
        }

        TEST(NativeFactsUse, TheProgramsOwnNameIsNotTheNative)
        {
            const NativeFacts natives(nullptr);
            auto statements = parsedSource("fun split(s)\n{\n    return 1\n}\nfun f(s)\n{\n    return split(s)\n}\n");
            ASSERT_EQ(statements.size(), 2u);

            Locations locs;
            const BodyIR ir = ast::analysis::buildFunction(*std::static_pointer_cast<FunctionStatement>(statements[1]), locs,
                                                            [](const std::string& n) { return n != "split" and n != "f"; }, natives);

            EXPECT_EQ(opsNamed(ir, "split"), std::vector<Op>({Op::Call}));

            // A native the program assigns is a name of the program's: its calls are calls of a value
            ast::ProgramEffects plain;
            ASSERT_TRUE(plain.analyze({parsedSource("fun f(s)\n{\n    return split(s)\n}\n")}, {}, {}, natives));
            ASSERT_NE(plain.bodyOf("f"), nullptr);
            EXPECT_EQ(opsNamed(*plain.bodyOf("f"), "split"), std::vector<Op>({Op::Native}));

            ast::ProgramEffects rebound;
            ASSERT_TRUE(rebound.analyze({parsedSource("split = 3\nfun f(s)\n{\n    return split(s)\n}\n")}, {}, {}, natives));
            ASSERT_NE(rebound.bodyOf("f"), nullptr);
            EXPECT_EQ(opsNamed(*rebound.bodyOf("f"), "split"), std::vector<Op>({Op::Call}));
            EXPECT_FALSE(rebound.invariant("split"));
        }

        TEST(NativeFactsUse, AnUnspeccedHostNativeIsUnknown)
        {
            VM vm;
            vm.defineNative("split", returnsSeven);

            const NativeFacts facts(&vm);
            EXPECT_EQ(facts.declaration("split"), nullptr);
            EXPECT_EQ(facts.kindOf("split"), NativeKind::None);

            // The base table's split is Fresh: the host's definition is what counts
            EXPECT_EQ(NativeFacts(nullptr).kindOf("split"), NativeKind::Fresh);
        }

        TEST(NativeFactsUse, AListsMethodsAndTheirArities)
        {
            const NativeFacts facts(nullptr);

            for (const char* method : {"push", "pop", "insert", "removeAt", "len"})
                EXPECT_TRUE(facts.isListMethod(method)) << method;

            // No `__` global of these names, or one that is not a list's
            for (const char* other : {"sort", "split", "__push", "strlen"})
                EXPECT_FALSE(facts.isListMethod(other)) << other;

            EXPECT_EQ(facts.arity("__push"), 2);
            EXPECT_EQ(facts.arity("__pop"), 1);
            EXPECT_EQ(facts.arity("__insert"), 3);
            EXPECT_EQ(facts.arity("__removeAt"), 2);
            EXPECT_EQ(facts.arity("__len"), 1);
            EXPECT_EQ(facts.arity("noSuchNative"), -1);
        }

        namespace
        {
            using ast::analysis::CallFact;
            using ast::analysis::FunctionTypes;
            using ast::analysis::ProgramTypes;
            using ast::analysis::Type;

            // A source typed with the base modules registered: what its function `f` was typed as
            struct TypedF
            {
                MockLogger<MockSink> logger;
                EntitySystem ecs;
                VM vm;
                std::queue<StatementPtr> statements;
                std::unique_ptr<ast::ProgramView> program;
                std::unique_ptr<ProgramTypes> types;
                const FunctionTypes* f = nullptr;

                explicit TypedF(const std::string& source)
                {
                    ecs.setupVm(vm);

                    Lexer lexer;
                    lexer.readFromText(source);
                    Parser parser(lexer.getTokens());
                    statements = parser.parse();
                    EXPECT_FALSE(parser.hasError()) << source;

                    program = std::make_unique<ast::ProgramView>(ast::readProgram(&vm, statements));
                    types = std::make_unique<ProgramTypes>(&vm, *program, &statements);

                    for (auto scan = statements; not scan.empty(); scan.pop())
                    {
                        const auto& s = scan.front();

                        if (s and s->kind() == AstKind::FunctionStatement and std::static_pointer_cast<FunctionStatement>(s)->name.text == "f")
                            f = &types->typeOf(*std::static_pointer_cast<FunctionStatement>(s), {});
                    }

                    EXPECT_NE(f, nullptr);
                }

                std::string returns() const { return f ? f->returns.text() : "<no f>"; }

                const CallFact* call(const std::string& name) const
                {
                    for (const auto& c : f->calls)
                        if (c.name == name)
                            return &c;

                    return nullptr;
                }
            };
        }

        TEST(NativeShapesTyped, SortOfAnIntListIsAnIntList)
        {
            // The worked example: sortList binds T to int, and its first parameter is Returned
            TypedF t("fun f() { var xs = [3, 1, 2]\nxs.push(4)\nreturn sort(xs) }\n");

            EXPECT_EQ(t.returns(), "[int]");

            const CallFact* sort = t.call("sort");
            ASSERT_NE(sort, nullptr);
            EXPECT_EQ(sort->what, CallFact::What::Native);
            EXPECT_EQ(sort->why, "");
        }

        TEST(NativeShapesTyped, PushWidensTheSite)
        {
            TypedF t("fun f() { var xs = [1]\nxs.push(\"a\")\nreturn xs }\n");

            EXPECT_EQ(t.returns(), "[int|string]");

            const CallFact* push = t.call("push");
            ASSERT_NE(push, nullptr);
            EXPECT_EQ(push->what, CallFact::What::ListNative);
        }

        TEST(NativeShapesTyped, PopIsTheElementOrNone)
        {
            TypedF t("fun f() { var xs = [1.5]\nreturn xs.pop() }\n");

            EXPECT_EQ(t.returns(), "float?");
        }

        TEST(NativeShapesTyped, AFreshListIsASiteOfItsCall)
        {
            // A copy is a list of its own: a later push widens it, and it is not taken for a typed list
            TypedF copied("fun f() { var xs = [1]\nvar ys = copy(xs)\nys.push(\"a\")\nreturn ys }\n");
            EXPECT_EQ(copied.returns(), "[int|string]");
            EXPECT_TRUE(copied.f->typedWrites.empty());

            // indexBy's table holds the list's very entries: a write through it reaches them
            TypedF indexed("fun f() { var people = [{\"name\": \"a\"}]\nvar byName = indexBy(people, \"name\")\nbyName[\"a\"].age = 3\nreturn people[0] }\n");
            EXPECT_EQ(indexed.returns(), "{int|string}?");
            EXPECT_TRUE(indexed.f->typedWrites.empty());
        }

        TEST(NativeShapesTyped, AFieldOfResultKeepsItsAlias)
        {
            // pick gives one of the outer list's entries: a push through it reaches the outer list's rows
            TypedF picked("fun f() { var outer = [[3, 1]]\nvar inner = pick(outer, 0, none)\ninner.push(\"s\")\nfor (var row : outer) { sort(row) }\nreturn outer[0] }\n");
            EXPECT_NE(picked.returns(), "[int]?");
            EXPECT_EQ(picked.returns(), "[int|string]?");

            // Or its fallback: a push through lookup's result reaches the default given
            TypedF looked("fun f() { var d = [1]\nvar t = {}\nvar r = lookup(t, \"x\", d)\nr.push(\"s\")\nsort(d)\nreturn d }\n");
            EXPECT_NE(looked.returns(), "[int]");
            EXPECT_EQ(looked.returns(), "[int|string]");
        }

        TEST(NativeShapesTyped, ALambdasCapturedLocalsEscape)
        {
            // The lambda is not followed: what it names of the function's locals is not known after it
            TypedF pushed("fun f() { var xs = [2, 1]\nvar g = fun() { xs.push(\"a\") }\ng()\nreturn sort(xs) }\n");
            EXPECT_NE(pushed.returns(), "[int]");

            TypedF assigned("fun f() { var n = 1\nvar g = fun() { n = \"s\" }\ng()\nreturn n }\n");
            EXPECT_EQ(assigned.returns(), "unknown");
        }

        TEST(NativeShapesTyped, AVariableJoinsEveryArgumentItBinds)
        {
            const NativeSpec larger("<T> T", {Param("T"), Param("T")});
            const auto shape = ast::analysis::parseSpec(larger);
            ASSERT_TRUE(shape.has_value());
            EXPECT_EQ(ProgramTypes::instantiate(*shape, {Type::of(Type::Int), Type::of(Type::Float)})->text(), "int|float");
        }

        TEST(NativeShapesTyped, FitsIsStrictOnElements)
        {
            const Type numbers = Type::listOf(Type::of(Type::Int | Type::Float));

            EXPECT_TRUE(ProgramTypes::fits(numbers, Type::listOf(Type::of(Type::Int))));
            EXPECT_FALSE(ProgramTypes::fits(numbers, Type::listOf(Type::of(Type::String))));
            EXPECT_FALSE(ProgramTypes::fits(Type::listOf(Type::of(Type::Int)), Type::listOf(Type::of(Type::Unknown))));

            // Nothing proved yet, a none not declared, an int where a float is: none fits
            EXPECT_FALSE(ProgramTypes::fits(numbers, Type::listOf(Type())));
            EXPECT_FALSE(ProgramTypes::fits(numbers, Type::listOf(Type::of(Type::Int)).join(Type::of(Type::None))));
            EXPECT_FALSE(ProgramTypes::fits(Type::of(Type::Float), Type::of(Type::Int)));
        }

        TEST(NativeShapesTyped, InstantiateBindsFromTheFirstKnownArgument)
        {
            const NativeSpec pair("<T> [T]", {Param("[T]"), Param("T")});
            const auto shape = ast::analysis::parseSpec(pair);
            ASSERT_TRUE(shape.has_value());

            // A list whose elements are nothing yet binds nothing: the second argument does
            auto bound = ProgramTypes::instantiate(*shape, {Type::listOf(Type()), Type::of(Type::String)});
            ASSERT_TRUE(bound.has_value());
            EXPECT_EQ(bound->text(), "[string]");

            // Bound only to what is nothing yet (a loop's first round), it is nothing yet, not unknown
            EXPECT_EQ(ProgramTypes::instantiate(*shape, {Type::listOf(Type()), Type()})->text(), "[nothing]");

            // A table where a list is wanted, or a count it does not take: no result
            EXPECT_FALSE(ProgramTypes::instantiate(*shape, {Type::tableOf(Type::of(Type::Int)), Type::of(Type::Int)}).has_value());
            EXPECT_FALSE(ProgramTypes::instantiate(*shape, {Type::listOf(Type::of(Type::Int))}).has_value());

            // A variable no argument binds is unknown
            const NativeSpec loose("<T> T", {Param("int")});
            const auto unbound = ast::analysis::parseSpec(loose);
            ASSERT_TRUE(unbound.has_value());
            EXPECT_EQ(ProgramTypes::instantiate(*unbound, {Type::of(Type::Int)})->text(), "unknown");

            // A trailing `?` parameter may be left out, others may not
            const NativeSpec sorting("<T> [T]", {Param("[T]"), Param("(T,T)->any?")});
            const auto sort = ast::analysis::parseSpec(sorting);
            ASSERT_TRUE(sort.has_value());
            EXPECT_EQ(ProgramTypes::instantiate(*sort, {Type::listOf(Type::of(Type::Int))})->text(), "[int]");
            EXPECT_FALSE(ProgramTypes::instantiate(*sort, {}).has_value());
        }
    }
}
