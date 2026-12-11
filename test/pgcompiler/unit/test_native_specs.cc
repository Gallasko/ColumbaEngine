#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/native_spec.h"
#include "Compiler/module_cache.h"
#include "Compiler/ast/analysis/native_facts.h"
#include "Compiler/ast/analysis/ssa.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/program_view.h"
#include "Compiler/ast/pass/effects.h"
#include "Compiler/ast/pass/list_methods.h"
#include "Compiler/ast/pass/native_overloads.h"
#include "ECS/entitysystem.h"
#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"
#include "Helpers/algorithmmodule.h"
#include "Helpers/base_native_specs.h"
#include "Helpers/jsonmodule.h"
#include "Helpers/randommodule.h"
#include "Helpers/szmodule.h"

#include "../fixtures/native_spec_check.h"

#include "../../mocklogger.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <queue>
#include <regex>
#include <set>
#include <string>
#include <tuple>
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

        namespace
        {
            // Exports `twice` with no spec
            class PlainTwiceModule : public NativeModule
            {
            public:
                PlainTwiceModule() { addNativeFunction("twice", returnsNine); }
            };
        }

        TEST(NativeSpecRegistration, AModuleExportingTheNameWithNoSpecAnswersForIt)
        {
            // Several modules exporting the name with no spec and one with a spec: the first that
            // exports it answers, as an import of it would define it, its spec or none
            VM vm;
            vm.addNativeModule("t", SpecModule());

            for (const char* name : {"p0", "p1", "p2", "p3", "p4", "p5", "p6", "p7"})
                vm.addNativeModule(name, PlainTwiceModule());

            const NativeDeclaration* expected = nullptr;

            for (const auto& [module, data] : vm.nativeModules)
            {
                if (not data.functions.count("twice"))
                    continue;

                const auto declaration = data.declarations.find("twice");
                expected = declaration == data.declarations.end() ? nullptr : &declaration->second;
                break;
            }

            EXPECT_EQ(vm.nativeDeclarationOf("twice"), expected);

            // One alone that exports it with no spec: none
            VM plain;
            plain.addNativeModule("p", PlainTwiceModule());
            EXPECT_EQ(plain.nativeDeclarationOf("twice"), nullptr);
        }

        TEST(NativeSpecRegistration, AModuleLoadedOverAHostsNativeBringsNoOverload)
        {
            // The host defined sort first: the import leaves it, and brings neither sort's overloads
            // nor their hidden names
            const std::string second = "fun f() { var xs = [3, 1, 2]\nreturn sort(xs) }\n__dprint(f())\n";

            for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                MockLogger<MockSink> logger;
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);

                vm.defineNative("sort", returnsSeven, {NativeSpec("int", {Param("[int]")})});

                EXPECT_EQ(vm.interpretFromText("import \"algorithm\"\n"), InterpretResult::OK);
                EXPECT_TRUE(vm.globalDeclarations.at("sort").overloads.empty());
                EXPECT_TRUE(IS_UNDEFINED(vm.findGlobal(overloadName("sort", 0))));

                vm.testOutput.clear();
                EXPECT_EQ(vm.interpretFromText(second), InterpretResult::OK);
                EXPECT_EQ(vm.testOutput, "7\n");
            }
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

            // The spec that parses could claim more than the native does: the name has none
            EXPECT_EQ(count, 0u);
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

            // The lists the analyses read before the specs (ssa.cpp nativeKind, summaries.cpp makesTable,
            // loop_ownership.cpp, ast_analysis.h isLen), indexBy read as Copy: the kind its specs give
            const std::unordered_map<std::string, NativeKind> oldNativeKind = {
                // algorithm
                {"contain", NativeKind::Fresh}, {"lookup", NativeKind::Lookup}, {"pick", NativeKind::Lookup},
                {"findBy", NativeKind::Entry}, {"indexBy", NativeKind::Copy}, {"copy", NativeKind::Copy},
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
                "readFile", "randomSeed", "readFileExact", "writeFile", "appendFile", "fileExists",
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
                // Outside, a string or a bool
                "readFileExact", "writeFile", "appendFile", "fileExists",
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
            EXPECT_EQ(facts.listMethodNatives(), joined(oldListNatives, oldIsLen));

            // Where push and insert put their value, and what pop and removeAt give
            EXPECT_EQ(facts.storedFrom("push"), 1);
            EXPECT_EQ(facts.storedFrom("__insert"), 2);
            EXPECT_FALSE(facts.storedFrom("merge"));
            EXPECT_EQ(differs({"pop", "__pop", "removeAt", "__removeAt", "findBy"}, [&](const std::string& n) { return facts.returnsEntry(n); }), "");

            // What gives its first argument back, by one of its specs at least
            for (const char* name : {"push", "__push", "insert", "__insert", "sort", "merge"})
                EXPECT_TRUE(facts.returnsFirst(name)) << name;

            for (const char* name : {"pop", "len", "copy"})
                EXPECT_FALSE(facts.returnsFirst(name)) << name;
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
            EXPECT_FALSE(facts.arity("noSuchNative"));
        }

        TEST(NativeFactsUse, AListsMethodsNeedNoModule)
        {
            // Every VM defines the `__` names: a VM with no module registered still knows a list's methods
            MockLogger<MockSink> logger;
            VM vm;
            ASSERT_FALSE(vm.hasNativeModule("algorithm"));

            Lexer lexer;
            lexer.readFromText("var v = [1]\nv.push(2)\n__dprint(v.len())\n");
            Parser parser(lexer.getTokens());
            auto statements = parser.parse();
            ASSERT_FALSE(parser.hasError());

            ListMethodsPass pass;
            pass.runPass(&vm, statements);
            EXPECT_EQ(pass.rewrittenCalls(), 2);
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

                // `setup`: what the host defines on the VM before the source is read
                explicit TypedF(const std::string& source, const std::function<void(VM&)>& setup = {})
                {
                    ecs.setupVm(vm);

                    if (setup)
                        setup(vm);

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
            EXPECT_EQ(sort->target, CallFact::Target::Native);
            EXPECT_EQ(sort->reason, "");
        }

        TEST(NativeShapesTyped, PushWidensTheSite)
        {
            TypedF t("fun f() { var xs = [1]\nxs.push(\"a\")\nreturn xs }\n");

            EXPECT_EQ(t.returns(), "[int|string]");

            const CallFact* push = t.call("push");
            ASSERT_NE(push, nullptr);
            EXPECT_EQ(push->target, CallFact::Target::ListNative);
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

        TEST(NativeShapesTyped, AScriptFunctionsListIsASiteOfItsCall)
        {
            // What mk returns is followed where it is called: a push widens it, at every level
            TypedF pushed("fun mk() { return [1] }\nfun f() { var ys = mk()\nys.push(\"a\")\nreturn ys }\n");
            EXPECT_EQ(pushed.returns(), "[int|string]");
            EXPECT_TRUE(pushed.f->typedWrites.empty());

            TypedF nested("fun mk() { return {a: [1]} }\nfun f() { var t = mk()\nt.a.push(\"a\")\nreturn t }\n");
            EXPECT_EQ(nested.returns(), "{[int|string]}");
            EXPECT_TRUE(nested.f->typedWrites.empty());
        }

        namespace
        {
            // Pushes a string into the list it is given
            Value pushesAString(VM* vm, int, Value* args)
            {
                vm->asVector(args[0])->fields.push_back(vm->createString("s"));
                return makeNoneValue();
            }

            // Adds a field holding a string to the table it is given
            Value addsAString(VM* vm, int, Value* args)
            {
                vm->asInstance(args[0])->setField("s", vm->createString("s"), vm);
                return makeNoneValue();
            }

            // Truthful specs that say the entries are written, not what with
            void defineWriters(VM& vm)
            {
                vm.defineNative("pushString", pushesAString, {NativeSpec("none", {Param("[any]", Reads | WritesElements)})});
                vm.defineNative("addString", addsAString, {NativeSpec("none", {Param("{any}", Reads | AddsFields)})});
            }
        }

        TEST(NativeShapesTyped, AWriteWithNoPlacementWritesTheParametersElements)
        {
            // What pushString writes is what its parameter holds: anything
            TypedF filled("fun f() { var xs = [2, 1]\npushString(xs)\nreturn xs }\n", defineWriters);
            EXPECT_EQ(filled.returns(), "[unknown]");

            TypedF stamped("fun f() { var t = {a: 1}\naddString(t)\nreturn t }\n", defineWriters);
            EXPECT_EQ(stamped.returns(), "{unknown}");

            // pop's `[T]` is the list's own elements: nothing new
            TypedF popped("fun f() { var xs = [2, 1]\nxs.pop()\nreturn xs }\n");
            EXPECT_EQ(popped.returns(), "[int]");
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

            EXPECT_TRUE(ProgramTypes::argumentFits(numbers, Type::listOf(Type::of(Type::Int))));
            EXPECT_FALSE(ProgramTypes::argumentFits(numbers, Type::listOf(Type::of(Type::String))));
            EXPECT_FALSE(ProgramTypes::argumentFits(Type::listOf(Type::of(Type::Int)), Type::listOf(Type::of(Type::Unknown))));

            // Nothing proved yet, a none not declared, an int where a float is: none fits
            EXPECT_FALSE(ProgramTypes::argumentFits(numbers, Type::listOf(Type())));
            EXPECT_FALSE(ProgramTypes::argumentFits(numbers, Type::listOf(Type::of(Type::Int)).join(Type::of(Type::None))));
            EXPECT_FALSE(ProgramTypes::argumentFits(Type::of(Type::Float), Type::of(Type::Int)));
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

        namespace
        {
            // The errors a run logged
            std::string overloadRunErrors;

            struct OverloadErrorCollector : public Logger::LogSink
            {
                virtual void processLog(const Logger::Info& info) override
                {
                    if (info.level == Logger::InfoLevel::error)
                        overloadRunErrors += info.message + "\n";
                }
            };

            // A list as text: [1, 2.000000, 3]
            const std::string ShowList =
                "import \"string\"\n"
                "fun show(xs) { var out = \"[\"\nvar first = true\n"
                "for (var v : xs) { if (not first) { out = out + \", \" }\nout = out + toString(v)\nfirst = false }\n"
                "return out + \"]\" }\n";

            // The worked example: a list of ints the function makes, pushed an int, sorted
            const std::string WorkedExample =
                "import \"algorithm\"\n" + ShowList +
                "fun f() { var xs = [3, 1, 2]\nxs.push(4)\nreturn sort(xs) }\n"
                "__dprint(show(f()))\n";

            struct OverloadRun
            {
                InterpretResult result = InterpretResult::OK;
                std::string output;
                std::string errors;
                bool fHoldsOverload = false;  // the function `f` calls sort@0
            };

            // The source run at a level, through the game's VM setup and the Ast front end
            OverloadRun runAt(const std::string& source, VmOptimizationLevel level)
            {
                MockLogger<OverloadErrorCollector> logger;
                overloadRunErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                OverloadRun run;
                run.result = vm.interpretFromText(source);
                run.output = vm.testOutput;
                // Each script compiled is numbered: `<script #4>` in one run is `<script #5>` in the next
                run.errors = std::regex_replace(overloadRunErrors, std::regex("<script #[0-9]+>"), "<script>");

                const Value f = vm.findGlobal("f");

                if (IS_CLOSURE(f))
                {
                    const Chunk& chunk = vm.asClosure(f)->function->chunk;

                    for (const Value& constant : chunk.constants)
                        run.fHoldsOverload = run.fHoldsOverload or (IS_STRING(constant) and vm.asString(constant, chunk) == overloadName("sort", 0));
                }

                return run;
            }

            // What the pass alone does to the source, in a VM set up as the game's
            struct OverloadPassRun
            {
                size_t rewritten = 0;
                size_t typed = 0;
            };

            OverloadPassRun passOn(const std::string& source)
            {
                MockLogger<MockSink> logger;
                EntitySystem ecs;
                VM vm;
                ecs.setupVm(vm);

                Lexer lexer;
                lexer.readFromText(source);
                Parser parser(lexer.getTokens());
                auto statements = parser.parse();
                EXPECT_FALSE(parser.hasError()) << source;

                NativeOverloadsPass pass;
                pass.runPass(&vm, statements);

                return {pass.rewrittenCalls(), pass.programsTyped()};
            }
        }

        TEST(NativeOverloads, AProvedIntListGoesToTheOverload)
        {
            EXPECT_EQ(passOn(WorkedExample).rewritten, 1u);

            // With a function to order them by, or a list of strings: the general one
            EXPECT_EQ(passOn("import \"algorithm\"\nfun f() { var xs = [3, 1]\nreturn sort(xs, fun(a, b) { return a > b }) }\n").rewritten, 0u);
            EXPECT_EQ(passOn("import \"algorithm\"\nfun f() { var xs = [\"b\", \"a\"]\nreturn sort(xs) }\n").rewritten, 0u);

            const OverloadRun plain = runAt(WorkedExample, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(WorkedExample, VmOptimizationLevel::O3);

            EXPECT_EQ(plain.result, InterpretResult::OK) << plain.errors;
            EXPECT_EQ(optimized.result, InterpretResult::OK) << optimized.errors;
            EXPECT_EQ(plain.output, "[1, 2, 3, 4]\n");
            EXPECT_EQ(optimized.output, plain.output);

            // The general function below O2, the overload at O3
            EXPECT_FALSE(plain.fHoldsOverload);
            EXPECT_TRUE(optimized.fHoldsOverload);
        }

        TEST(NativeOverloads, EqualNumbersKeepTheirOrder)
        {
            // An empty list and a list of one, proved lists of ints: an int pushed and taken back
            const std::string source =
                "import \"algorithm\"\n" + ShowList +
                "fun mixed() { var xs = [1, 1.0, 2, 1]\nreturn sort(xs) }\n"
                "fun empty() { var xs = [5]\nxs.pop()\nreturn sort(xs) }\n"
                "fun one() { var xs = [5]\nreturn sort(xs) }\n"
                "__dprint(show(mixed()))\n__dprint(show(empty()))\n__dprint(show(one()))\n";

            EXPECT_EQ(passOn(source).rewritten, 3u);

            const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

            EXPECT_EQ(plain.result, InterpretResult::OK) << plain.errors;
            EXPECT_EQ(optimized.result, InterpretResult::OK) << optimized.errors;
            EXPECT_EQ(plain.output, "[1, 1.000000, 1, 2]\n[]\n[5]\n");
            EXPECT_EQ(optimized.output, plain.output);
        }

        TEST(NativeOverloads, AnEscapedListIsNotProved)
        {
            const std::string source =
                "import \"algorithm\"\n"
                "fun g(v) { v.push(\"a\") }\n"
                "fun f() { var xs = [2, 1]\ng(xs)\nreturn sort(xs) }\n"
                "__dprint(f())\n";

            EXPECT_EQ(passOn(source).rewritten, 0u);

            // Held in a table and written through it, kept by the function that made it, or a parameter
            EXPECT_EQ(passOn("import \"algorithm\"\nfun f() { var xs = [2, 1]\nvar t = {}\nt.k = xs\nt.k.push(\"a\")\nreturn sort(xs) }\n").rewritten, 0u);
            EXPECT_EQ(passOn("import \"algorithm\"\nvar keep = []\nfun mk() { var l = [2, 1]\nkeep = l\nreturn l }\nfun spoil() { keep.push(\"a\") }\n"
                             "fun f() { var ys = mk()\nspoil()\nreturn sort(ys) }\n").rewritten, 0u);
            EXPECT_EQ(passOn("import \"algorithm\"\nfun f(xs) { return sort(xs) }\n").rewritten, 0u);

            const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

            EXPECT_EQ(plain.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(optimized.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(plain.errors.find("sort expects all numbers or all strings"), std::string::npos) << plain.errors;
            EXPECT_EQ(optimized.errors, plain.errors);
            EXPECT_FALSE(optimized.fHoldsOverload);
        }

        namespace
        {
            // A loop, so that no pass takes the function's body for a value
            const std::string Busy = "var n = 0\nfor (var i = 0; i < 3; i++) { n = n + i }\n";

            // The source raises sort's error at O0 and the same at O3, with no rewrite
            void expectSortRaisesAlike(const std::string& source)
            {
                EXPECT_EQ(passOn(source).rewritten, 0u) << source;

                const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
                const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

                EXPECT_EQ(plain.result, InterpretResult::RUNTIME_ERROR) << source;
                EXPECT_EQ(optimized.result, InterpretResult::RUNTIME_ERROR) << source << "\n" << optimized.output;
                EXPECT_NE(plain.errors.find("sort expects all numbers or all strings"), std::string::npos) << plain.errors;
                EXPECT_EQ(optimized.errors, plain.errors) << source;
                EXPECT_FALSE(optimized.fHoldsOverload) << source;
            }
        }

        TEST(NativeOverloads, AListAScriptFunctionReturnsIsFollowed)
        {
            const std::string mk = "fun mk() { " + Busy + "return [2, 1] }\n";

            // A string pushed into it after the call
            expectSortRaisesAlike("import \"algorithm\"\n" + mk + "fun f() { var ys = mk()\nys.push(\"a\")\nreturn sort(ys) }\n__dprint(f())\n");

            // Pushed by a script function it is given to
            expectSortRaisesAlike("import \"algorithm\"\n" + mk + "fun g(v) { " + Busy + "v.push(\"a\") }\n"
                                  "fun f() { var ys = mk()\ng(ys)\nreturn sort(ys) }\n__dprint(f())\n");

            // A list held in the table returned, pushed through it
            expectSortRaisesAlike("import \"algorithm\"\nfun mk() { " + Busy + "return {a: [2, 1]} }\n"
                                  "fun f() { var t = mk()\nt.a.push(\"s\")\nvar xs = lookup(t, \"a\", [0])\nreturn sort(xs) }\n__dprint(f())\n");

            // Nothing written into it: still proved
            const std::string kept = "import \"algorithm\"\n" + ShowList + mk + "fun f() { var ys = mk()\nreturn sort(ys) }\n__dprint(show(f()))\n";
            EXPECT_EQ(passOn(kept).rewritten, 1u);

            const OverloadRun plain = runAt(kept, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(kept, VmOptimizationLevel::O3);
            EXPECT_EQ(plain.output, "[1, 2]\n");
            EXPECT_EQ(optimized.output, plain.output);
        }

        TEST(NativeOverloads, ASpecifiersListIsNotProved)
        {
            // A specifier converts what it is given, it does not keep later writes out: a list without a
            // site of the function is not followed, whatever its type says
            expectSortRaisesAlike("import \"algorithm\"\nfun f() { var xs: [int] = [2, 1]\nxs.push(\"a\")\nreturn sort(xs) }\n__dprint(f())\n");
            expectSortRaisesAlike("import \"algorithm\"\nfun f(xs: [int]) { xs.push(\"a\")\nreturn sort(xs) }\n__dprint(f([2, 1]))\n");
            expectSortRaisesAlike("import \"algorithm\"\nfun g(v) { " + Busy + "v.push(\"a\") }\n"
                                  "fun f(xs: [int]) { g(xs)\nreturn sort(xs) }\n__dprint(f([2, 1]))\n");
        }

        TEST(NativeOverloads, ASiteSeededFromAWordStaysForeign)
        {
            // A list typed only by an annotation is shared: something else may write to it, the
            // annotation says only what entered. What a return type, a parameter's list or a copy of one
            // gives is followed as foreign, and so is a value read out of it. The re-review's repros
            // a_glob_twice
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "const G = [2, 1]\n"
                "fun mk() { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return G }\n"
                "fun f() { var a = mk()\n"
                "var b = mk()\n"
                "b.push(\"a\")\n"
                "return sort(a) }\n"
                "var r = f()\n"
            );

            // a_glob_var
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk() { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return G }\n"
                "fun f() { var a = mk()\n"
                "var b = mk()\n"
                "b.push(\"a\")\n"
                "return sort(a) }\n"
                "var r = f()\n"
            );

            // a_id_after
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun id(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return v }\n"
                "fun f() { var xs = [2, 1]\n"
                "var ys = id(xs)\n"
                "xs.push(\"a\")\n"
                "return sort(ys) }\n"
                "var r = f()\n"
            );

            // a_store_param
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun mk(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var l = [2, 1]\n"
                "t.k = l\n"
                "return l }\n"
                "fun f() { var t = {}\n"
                "var ys = mk(t)\n"
                "t.k.push(\"a\")\n"
                "return sort(ys) }\n"
                "var r = f()\n"
            );

            // c_lookup
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun mk(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return lookup(t, \"a\", [0]) }\n"
                "fun f() { var t = {a: [2, 1]}\n"
                "var ys = mk(t)\n"
                "t.a.push(\"x\")\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // b_spec_global
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk(): [int] { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return G }\n"
                "fun poke() { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "G.push(\"a\") }\n"
                "fun f() { var a = mk()\n"
                "poke()\n"
                "return sort(a) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // b_spec_twice
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk(): [int] { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return G }\n"
                "fun f() { var a = mk()\n"
                "var b = mk()\n"
                "b.push(\"a\")\n"
                "return sort(a) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // b_spec_param
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun mk(v): [int] { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return v }\n"
                "fun f() { var xs = [2, 1]\n"
                "var ys = mk(xs)\n"
                "xs.push(\"a\")\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // b_spec_rec
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk(k): [int] { if (k > 0) { return mk(k - 1) }\n"
                "return G }\n"
                "fun f() { var a = mk(2)\n"
                "G.push(\"a\")\n"
                "return sort(a) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // c_param_spec
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun mk(v: [int]) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return v }\n"
                "fun f() { var xs = [2, 1]\n"
                "var ys = mk(xs)\n"
                "xs.push(\"a\")\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // c_local_spec
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk() { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var l: [int] = G\n"
                "return l }\n"
                "fun f() { var a = mk()\n"
                "G.push(\"a\")\n"
                "return sort(a) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // c_nested_spec
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun mk(): {[int]} { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return {a: G} }\n"
                "fun f() { var t = mk()\n"
                "G.push(\"x\")\n"
                "var ys = lookup(t, \"a\", [0])\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // d_copy_param
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun poke(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "t.l.push(\"a\") }\n"
                "fun f(xs: [int], t) { poke(t)\n"
                "var ys = copy(xs)\n"
                "return sort(ys) }\n"
                "var a = [2, 1]\n"
                "var r = f(a, {l: a})\n"
                "__dprint(r[0])\n"
            );

            // d_copy_local_spec
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun f() { var xs: [int] = G\n"
                "G.push(\"a\")\n"
                "var ys = copy(xs)\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );

            // A value read out of a specifier's list, pushed into a list of the function's own
            expectSortRaisesAlike("import \"algorithm\"\nfun poke(t) { " + Busy + "t.l.push(\"a\") }\n"
                                  "fun f(xs: [int], t) { poke(t)\nvar ys = []\nfor (var v : xs) { ys.push(v) }\nreturn sort(ys) }\n"
                                  "var a = [2, 1]\n__dprint(f(a, {l: a}))\n");

            // Or by a callee given it, into the list the callee returns
            expectSortRaisesAlike("import \"algorithm\"\nfun poke(t) { " + Busy + "t.l.push(\"a\") }\n"
                                  "fun mk(v) { " + Busy + "var out = []\nfor (var x : v) { out.push(x) }\nreturn out }\n"
                                  "fun f(xs: [int], t) { poke(t)\nvar ys = mk(xs)\nreturn sort(ys) }\n"
                                  "var a = [2, 1]\n__dprint(f(a, {l: a}))\n");
        }

        TEST(NativeOverloads, AValueACalleeReadsFromAWordIsAWord)
        {
            // A callee reads a scalar out of a foreign list and gives it back: what the caller makes of it
            // is a word too, through any number of callees. The second re-review's repros
            // e_scalar_callee
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun poke(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "t.l.push(\"a\") }\n"
                "fun last(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var r = 0\n"
                "for (var x : v) { r = x }\n"
                "return r }\n"
                "fun f(xs: [int], t) { poke(t)\n"
                "var ys = [last(xs), 1]\n"
                "return sort(ys) }\n"
                "var a = [2, 1]\n"
                "var r = f(a, {l: a})\n"
                "__dprint(r[0])\n"
            );

            // e_scalar_callee_idx
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun poke(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "t.l.push(\"a\") }\n"
                "fun third(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var x = v[2]\n"
                "if (x == none) { return 0 }\n"
                "return x }\n"
                "fun f(xs: [int], t) { poke(t)\n"
                "var ys = [third(xs), 1]\n"
                "return sort(ys) }\n"
                "var a = [2, 1]\n"
                "var r = f(a, {l: a})\n"
                "__dprint(r[0])\n"
            );

            // e3_two_level
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "fun poke(t) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "t.l.push(\"a\") }\n"
                "fun last(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var r = 0\n"
                "for (var x : v) { r = x }\n"
                "return r }\n"
                "fun mk(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "return [last(v), 1] }\n"
                "fun f(xs: [int], t) { poke(t)\n"
                "var ys = mk(xs)\n"
                "return sort(ys) }\n"
                "var a = [2, 1]\n"
                "var r = f(a, {l: a})\n"
                "__dprint(r[0])\n"
            );

            // e6_local_annot_scalar
            expectSortRaisesAlike(
                "import \"algorithm\"\n"
                "var G = [2, 1]\n"
                "fun spoil() { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "G.push(\"a\") }\n"
                "fun last(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "var r = 0\n"
                "for (var x : v) { r = x }\n"
                "return r }\n"
                "fun f() { var xs: [int] = G\n"
                "spoil()\n"
                "var ys = [last(xs), 1]\n"
                "return sort(ys) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
            );
        }

        TEST(NativeOverloads, AnEscapedListReadLeavesTheRestProved)
        {
            // Reading an own list that escaped gives unknown already: the unrelated sort is still the overload
            const std::string escapedRead =
                "import \"algorithm\"\n"
                "fun g(v) { var n = 0\n"
                "for (var i = 0; i < 3; i++) { n = n + i }\n"
                "v.push(9) }\n"
                "fun f() { var a = [5]\n"
                "g(a)\n"
                "var x = a[0]\n"
                "var xs = [2, 1]\n"
                "return sort(xs) }\n"
                "var r = f()\n"
                "__dprint(r[0])\n"
                ;

            EXPECT_EQ(passOn(escapedRead).rewritten, 1u);

            const OverloadRun plain = runAt(escapedRead, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(escapedRead, VmOptimizationLevel::O3);
            EXPECT_EQ(plain.result, InterpretResult::OK) << plain.errors;
            EXPECT_EQ(plain.output, "1\n");
            EXPECT_EQ(optimized.output, plain.output) << optimized.errors;
            EXPECT_TRUE(optimized.fHoldsOverload);
        }

        TEST(NativeOverloads, AWriteTheSpecPlacesNowhereIsNotProved)
        {
            // pushString's spec says it writes the list's entries: the overload is not taken where the general sort raises
            const std::string source = "import \"algorithm\"\nfun f() { var xs = [2, 1]\npushString(xs)\nreturn sort(xs) }\n__dprint(f())\n";
            std::string errors[2];
            size_t i = 0;

            for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                MockLogger<OverloadErrorCollector> logger;
                overloadRunErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                defineWriters(vm);

                EXPECT_EQ(vm.interpretFromText(source), InterpretResult::RUNTIME_ERROR) << vm.testOutput;
                errors[i++] = std::regex_replace(overloadRunErrors, std::regex("<script #[0-9]+>"), "<script>");
            }

            EXPECT_NE(errors[0].find("sort expects all numbers or all strings"), std::string::npos) << errors[0];
            EXPECT_EQ(errors[1], errors[0]);
        }

        TEST(NativeOverloads, TheProgramsSortIsLeftAlone)
        {
            const std::string source =
                "import \"algorithm\"\n"
                "fun sort(x) { return 0 }\n"
                "fun f() { var xs = [3, 1]\nreturn sort(xs) }\n"
                "__dprint(f())\n";

            EXPECT_EQ(passOn(source).rewritten, 0u);

            const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

            EXPECT_EQ(plain.output, "0\n");
            EXPECT_EQ(optimized.output, plain.output);
            EXPECT_FALSE(optimized.fHoldsOverload);
        }

        TEST(NativeOverloads, NoImportNoRewrite)
        {
            const std::string source =
                "fun f() { var xs = [3, 1, 2]\nxs.push(4)\nreturn sort(xs) }\n"
                "__dprint(f())\n";

            EXPECT_EQ(passOn(source).rewritten, 0u);

            const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

            EXPECT_EQ(optimized.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(optimized.errors.find("Undefined global variable 'sort'."), std::string::npos) << optimized.errors;
            EXPECT_EQ(optimized.errors, plain.errors);
        }

        TEST(NativeOverloads, APgcWithTheOverloadRunsInAFreshVm)
        {
            MockLogger<MockSink> logger;

            const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("pg_native_overloads_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
            std::filesystem::create_directories(dir);

            const std::string script = (dir / "s.pg").string();
            const std::string pgc = (dir / "s.pgc").string();

            {
                std::ofstream out(script);
                out << WorkedExample;
            }

            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                EXPECT_EQ(vm.interpretFromFile(script, true, pgc), InterpretResult::OK);
            }

            {
                std::ifstream in(pgc, std::ios::binary);
                const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                EXPECT_NE(bytes.find(overloadName("sort", 0)), std::string::npos);
            }

            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);
            EXPECT_EQ(vm.interpretFromBytecodeFile(pgc), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "[1, 2, 3, 4]\n");

            std::filesystem::remove_all(dir);
        }

        TEST(NativeOverloads, AModuleFollowsTheProgramItIsImportedBy)
        {
            // A module's sort is the program's own when the script defines one: the module compiled
            // under another program, with the overload, is not taken from the cache
            MockLogger<MockSink> logger;
            modulecache::clear();

            const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("pg_native_overloads_module_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
            std::filesystem::create_directories(dir);

            const auto write = [&dir](const std::string& name, const std::string& text) {
                std::ofstream out(dir / name, std::ios::trunc);
                out << text;
            };

            write("lib.pg", "import \"algorithm\"\nfun f() { var xs = [3, 1, 2]\nreturn sort(xs) }\n");
            write("a.pg", "import \"lib\"\n__dprint(f()[0])\n");
            write("b.pg", "import \"lib\"\nfun sort(x) { return [0] }\n__dprint(f()[0])\n");

            // What it printed, and whether the module's `f` calls the overload
            const auto run = [&dir](const std::string& name, VmOptimizationLevel level) {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                EXPECT_EQ(vm.interpretFromFile((dir / name).string()), InterpretResult::OK) << name;

                bool overload = false;
                const Value f = vm.findGlobal("f");

                if (IS_CLOSURE(f))
                {
                    const Chunk& chunk = vm.asClosure(f)->function->chunk;

                    for (const Value& constant : chunk.constants)
                        overload = overload or (IS_STRING(constant) and vm.asString(constant, chunk) == overloadName("sort", 0));
                }

                return vm.testOutput + (overload ? "overload" : "");
            };

            EXPECT_EQ(run("a.pg", VmOptimizationLevel::O3), "1\noverload");
            EXPECT_EQ(run("b.pg", VmOptimizationLevel::O3), "0\n");
            EXPECT_EQ(run("b.pg", VmOptimizationLevel::O0), "0\n");

            // The same program again takes what it compiled
            const size_t taken = modulecache::counts().taken;
            EXPECT_EQ(run("a.pg", VmOptimizationLevel::O3), "1\noverload");
            EXPECT_EQ(modulecache::counts().taken, taken + 1);

            std::filesystem::remove_all(dir);
            modulecache::clear();
        }

        TEST(NativeOverloads, AGlobalReassignedByAnEarlierScriptIsNotTheNative)
        {
            // Two scripts on one VM, as the Columba runner runs them: the first writes the global the
            // second calls, which no ProgramView of the second can see
            const std::string second = "fun f() { var xs = [3, 1, 2]\nreturn sort(xs) }\n__dprint(f())\n";

            const auto runBoth = [&second](const std::string& first, VmOptimizationLevel level) {
                MockLogger<OverloadErrorCollector> logger;
                overloadRunErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);

                EXPECT_EQ(vm.interpretFromText(first), InterpretResult::OK) << first;

                // The declaration still says sort's, the global is not it any more
                EXPECT_EQ(vm.nativeDeclarationOf("sort"), nullptr);

                vm.testOutput.clear();
                OverloadRun run;
                run.result = vm.interpretFromText(second);
                run.output = vm.testOutput;
                run.errors = std::regex_replace(overloadRunErrors, std::regex("<script #[0-9]+>"), "<script>");
                return run;
            };

            // A native of another function: len's answer, not the list sorted
            for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
            {
                const OverloadRun run = runBoth("import \"algorithm\"\nsort = len\n", level);
                EXPECT_EQ(run.result, InterpretResult::OK) << run.errors;
                EXPECT_EQ(run.output, "3\n");
            }

            // No function at all: the call raises at every level
            const OverloadRun plain = runBoth("import \"algorithm\"\nsort = 42\n", VmOptimizationLevel::O0);
            const OverloadRun optimized = runBoth("import \"algorithm\"\nsort = 42\n", VmOptimizationLevel::O3);
            EXPECT_EQ(plain.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_EQ(optimized.result, InterpretResult::RUNTIME_ERROR);
            EXPECT_NE(plain.errors.find("Can only call functions and classes"), std::string::npos) << plain.errors;
            EXPECT_EQ(optimized.errors, plain.errors);
        }

        TEST(NativeOverloads, TheHiddenNameCalledByAScriptChecksItsArguments)
        {
            // The lexer takes `@`: a script can name the overload, and gets an error, not a crash
            for (const std::string call : {"sort@0(\"x\")", "sort@0()", "sort@0([2, 1], 3)"})
            {
                for (auto level : {VmOptimizationLevel::O0, VmOptimizationLevel::O3})
                {
                    const OverloadRun run = runAt("import \"algorithm\"\n__dprint(" + call + ")\n", level);
                    EXPECT_EQ(run.result, InterpretResult::RUNTIME_ERROR) << call;
                    EXPECT_NE(run.errors.find("sort@0 expects exactly 1 list of numbers"), std::string::npos) << call << "\n" << run.errors;
                }
            }
        }

        TEST(NativeOverloads, AProgramOwningAHiddenNameIsLeftAlone)
        {
            // The program writes or defines sort@0: a call rewritten to it would run the program's value
            for (const std::string owner : {"sort@0 = len\n", "fun sort@0(x) { return [0] }\n"})
            {
                const std::string source =
                    "import \"algorithm\"\n" + ShowList + owner +
                    "fun f() { var xs = [3, 1, 2]\nreturn sort(xs) }\n"
                    "__dprint(show(f()))\n";

                EXPECT_EQ(passOn(source).rewritten, 0u) << owner;

                const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
                const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

                EXPECT_EQ(plain.output, "[1, 2, 3]\n") << owner << plain.errors;
                EXPECT_EQ(optimized.output, plain.output) << owner << optimized.errors;
            }
        }

        TEST(NativeOverloads, NoOverloadedCallTypesNothing)
        {
            const std::string source =
                "import \"algorithm\"\n"
                "fun f() { var xs = [3, 1]\nxs.push(2)\nreturn len(xs) }\n"
                "__dprint(f())\n";

            const OverloadPassRun none = passOn(source);
            EXPECT_EQ(none.rewritten, 0u);
            EXPECT_EQ(none.typed, 0u);

            EXPECT_EQ(passOn(WorkedExample).typed, 1u);

            // A sort in top-level code only: no function to type
            EXPECT_EQ(passOn("import \"algorithm\"\nvar xs = [3, 1]\n__dprint(len(sort(xs)))\n").typed, 0u);

            const OverloadRun plain = runAt(source, VmOptimizationLevel::O0);
            const OverloadRun optimized = runAt(source, VmOptimizationLevel::O3);

            EXPECT_EQ(plain.output, "3\n");
            EXPECT_EQ(optimized.output, plain.output);
        }

        namespace
        {
            std::string joined(const std::vector<std::string>& lines)
            {
                std::string out;

                for (const auto& line : lines)
                    out += line + "\n";

                return out;
            }

            // Pushes into its argument, declared as reading it only
            Value pushesOne(VM* vm, int, Value* args)
            {
                vm->asVector(args[0])->fields.push_back(makeIntValue(1));
                return makeNoneValue();
            }

            // Keeps each list it is given, declared as reading it only
            std::vector<Value> keptLists;

            Value keepsList(VM* vm, int, Value* args)
            {
                keptLists.push_back(vm->retainValue(args[0]));
                return makeNoneValue();
            }

            // Keeps the function it is given, for callsKept to call once it has returned
            Value keptFunction = makeNoneValue();

            Value keepsFunction(VM* vm, int, Value* args)
            {
                vm->releaseAndDelete(keptFunction);
                keptFunction = vm->retainValue(args[0]);
                return makeNoneValue();
            }

            Value callsKept(VM* vm, int, Value*)
            {
                const Value one = makeIntValue(1);
                return vm->callFromNative(keptFunction, 1, &one);
            }

            // Keeps the function it is given without a retain, and calls it on its next call
            Value storedUnretained = makeNoneValue();

            Value callsTheOneBefore(VM* vm, int, Value* args)
            {
                if (IS_NONE(storedUnretained))
                {
                    storedUnretained = args[0];
                    return makeNoneValue();
                }

                const Value one = makeIntValue(1);
                const Value before = storedUnretained;
                storedUnretained = makeNoneValue();

                vm->releaseAndDelete(vm->callFromNative(before, 1, &one));
                return makeNoneValue();
            }

            // Calls its function with a value none of its list holds
            Value callsWithAStranger(VM* vm, int, Value* args)
            {
                const Value pair[2] = {makeIntValue(-1000), makeIntValue(-1000)};
                vm->releaseAndDelete(vm->callFromNative(args[1], 2, pair));
                return makeNoneValue();
            }

            // Keeps the list it is given beside a function
            Value keepsListBesideAFunction(VM* vm, int, Value* args)
            {
                keptLists.push_back(vm->retainValue(args[0]));
                return makeNoneValue();
            }

            // sort's overload turned the other way round
            Value sortsDescending(VM* vm, int, Value* args)
            {
                auto& fields = vm->asVector(args[0])->fields;
                auto valueOf = [](const Value& v) { return IS_INT(v) ? static_cast<double>(AS_INT(v)) : AS_DOUBLE(v); };

                std::stable_sort(fields.begin(), fields.end(), [&](const Value& a, const Value& b) { return valueOf(a) > valueOf(b); });

                return vm->retainValue(args[0]);
            }

            Value listOf(VM& vm, const std::vector<Value>& entries)
            {
                const Value list = vm.createVector();
                vm.asVector(list)->fields = entries;
                return list;
            }

            NativeDeclaration declared(NativeSpec spec)
            {
                NativeDeclaration d;
                d.specs.push_back(std::move(spec));
                return d;
            }
        }

        TEST(NativeSpecCheck, EveryBaseNativeHoldsItsSpec)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);
            vm.addNativeModule("random", RandomModule{});

            // Those needing an engine context or doing I/O have their specs parsed only; readFile is
            // read on a file of the test's own
            // json and sz parse only real text and sz writes only a file table: they have sets of their own
            const std::set<std::string> skip = {"ecs", "file", "os", "sys", "texture", "ui", "scene", "input", "window", "renderer", "theme", "log", "json", "sz"};

            std::vector<std::string> notes;
            std::vector<std::string> lines = checkModules(vm, skip, &notes);

            const std::filesystem::path path = std::filesystem::temp_directory_path() / ("pg_native_spec_check_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + ".txt");

            {
                std::ofstream out(path, std::ios::trunc);
                out << "first line\nsecond line\n";
            }

            const auto& file = vm.nativeModules.at("file");
            const auto read = checkNativeOn(vm, "readFile", file.functions.at("readFile"), file.declarations.at("readFile"), {{vm.createString(path.string())}}, &notes);
            lines.insert(lines.end(), read.begin(), read.end());

            // substring(s, start, end) fits only where 0 <= start <= end <= the length: few of the sets
            // made from its types do, so it has sets of its own
            const auto& string = vm.nativeModules.at("string");
            std::vector<std::vector<Value>> between;

            for (const auto& [text, start, end] : std::vector<std::tuple<const char*, int, int>>{
                     {"Hello World", 0, 5}, {"Hello World", 6, 11}, {"ab", 1, 1}, {"", 0, 0}, {"a string long enough to live on the heap", 2, 10}})
                between.push_back({vm.createString(text), makeIntValue(start), makeIntValue(end)});

            const auto cut = checkNativeOn(vm, "substring", string.functions.at("substring"), string.declarations.at("substring"), std::move(between), &notes);
            lines.insert(lines.end(), cut.begin(), cut.end());

            // json and sz, each native on texts it reads: parse and stringify on what they take, check on
            // text good and bad
            const auto onTexts = [&](const std::string& module, const std::string& name, const std::vector<std::string>& texts) {
                const auto& data = vm.nativeModules.at(module);
                std::vector<std::vector<Value>> sets;

                for (const auto& text : texts)
                    sets.push_back({vm.createString(text)});

                const auto found = checkNativeOn(vm, name, data.functions.at(name), data.declarations.at(name), std::move(sets), &notes);
                lines.insert(lines.end(), found.begin(), found.end());
            };

            const std::vector<std::string> jsonTexts = {"{\"a\": 1, \"b\": [1, 2.5, \"x\"]}", "[]", "null", "\"text\"", "{\"nested\": {\"deep\": true}}"};
            // .sz texts as stringify writes them: a file of no object, then files of one object of a field each
            std::vector<std::string> szTexts;

            for (int i = 0; i < 5; ++i)
            {
                Value file = vm.createTable();
                vm.asInstance(file)->setField("__version", vm.createString("1.0.0"), &vm, true);

                if (i > 0)
                {
                    Value object = vm.createTable();
                    vm.asInstance(object)->setField("__className", vm.createString("Object" + std::to_string(i)), &vm, true);
                    vm.asInstance(object)->setField("value", makeIntValue(i), &vm, true);
                    vm.asInstance(file)->setField("object", object, &vm, true);
                }

                szTexts.push_back(vm.asString(SzModule::nativeStringify(&vm, 1, &file)));
            }

            onTexts("json", "parse", jsonTexts);
            onTexts("json", "check", {"{\"a\": 1}", "[1, 2", "not json", "true", ""});
            onTexts("sz", "parse", szTexts);
            onTexts("sz", "check", {szTexts[0], szTexts[1], "not sz {", "", "}"});

            {
                const auto& json = vm.nativeModules.at("json");
                std::vector<std::vector<Value>> values;

                for (const auto& text : jsonTexts)
                {
                    Value parsedText = vm.createString(text);
                    values.push_back({JsonModule::nativeParse(&vm, 1, &parsedText)});
                    vm.releaseAndDelete(parsedText);
                }

                // The same values with an indent: spec 1
                for (size_t i = 0, n = values.size(); i < n; ++i)
                {
                    Value text = vm.createString(jsonTexts[i]);
                    values.push_back({JsonModule::nativeParse(&vm, 1, &text), makeIntValue(static_cast<int64_t>(i))});
                    vm.releaseAndDelete(text);
                }

                const auto found = checkNativeOn(vm, "stringify", json.functions.at("stringify"), json.declarations.at("stringify"), std::move(values), &notes);
                lines.insert(lines.end(), found.begin(), found.end());
            }

            {
                const auto& sz = vm.nativeModules.at("sz");
                std::vector<std::vector<Value>> files;

                for (const auto& text : szTexts)
                {
                    Value parsedText = vm.createString(text);
                    files.push_back({SzModule::nativeParse(&vm, 1, &parsedText)});
                    vm.releaseAndDelete(parsedText);
                }

                const auto found = checkNativeOn(vm, "stringify", sz.functions.at("stringify"), sz.declarations.at("stringify"), std::move(files), &notes);
                lines.insert(lines.end(), found.begin(), found.end());
            }

            std::filesystem::remove(path);

            EXPECT_TRUE(lines.empty()) << joined(lines);

            // Every spec checked ran on at least 5 sets that fit it and did not throw, its counts read.
            // The exceptions are checked on sets by hand instead, as many as said here: readFile, of the
            // skipped file module, and substring's (string, int, int)
            const std::regex ran(R"(^(\S+ spec \d+): ran (\d+) of (\d+) sets (made from its types|by hand), (\d+) threw, (\d+) counts unread$)");
            // json and sz share parse, check and stringify: the number is the least either runs
            const std::map<std::string, int> byHand = {{"readFile spec 0", 1}, {"substring spec 1", 5}, {"parse spec 0", 5}, {"check spec 0", 5},
                                                       {"stringify spec 0", 5}, {"stringify spec 1", 5}};
            std::set<std::string> generated;

            for (const auto& note : notes)
            {
                std::smatch m;

                if (not std::regex_match(note, m, ran))
                    continue;

                const std::string spec = m[1].str();
                const int clean = std::stoi(m[2].str());

                EXPECT_EQ(m[6].str(), "0") << note;

                if (m[4].str() == "by hand")
                {
                    ASSERT_TRUE(byHand.count(spec)) << note;
                    EXPECT_GE(clean, byHand.at(spec)) << note;
                }
                else
                {
                    generated.insert(spec);

                    if (not byHand.count(spec))
                        EXPECT_GE(clean, 5) << note;
                }
            }

            EXPECT_GE(generated.size(), 50u) << joined(notes);

            // What cannot be tested is said, not passed over
            EXPECT_NE(std::find(notes.begin(), notes.end(), "sqrt spec 0: Pure trusted, not tested"), notes.end()) << joined(notes);
            EXPECT_NE(std::find(notes.begin(), notes.end(), "readFile spec 0: Outside trusted, not tested"), notes.end()) << joined(notes);
            std::cout << joined(notes);
        }

        TEST(NativeSpecCheck, ALieIsCaught)
        {
            MockLogger<MockSink> logger;
            VM vm;

            const auto lines = checkNative(vm, "lies", pushesOne, declared(NativeSpec("none", {Param("[int]")})), 1);

            ASSERT_EQ(lines.size(), 1u) << joined(lines);
            EXPECT_NE(lines[0].find("WritesElements"), std::string::npos) << lines[0];
            EXPECT_EQ(lines[0].rfind("lies spec 0: ", 0), 0u) << lines[0];
        }

        TEST(NativeSpecCheck, AKeptArgumentIsCaught)
        {
            MockLogger<MockSink> logger;
            VM vm;

            const auto lines = checkNative(vm, "keeps", keepsList, declared(NativeSpec("none", {Param("[int]")})), 1);

            ASSERT_EQ(lines.size(), 1u) << joined(lines);
            EXPECT_NE(lines[0].find("Keeps"), std::string::npos) << lines[0];

            // Declared, the same native holds
            EXPECT_TRUE(checkNative(vm, "keeps", keepsList, declared(NativeSpec("none", {Param("[int]", Reads | Keeps)})), 1).empty());

            for (const Value& list : keptLists)
                vm.releaseAndDelete(list);

            keptLists.clear();
        }

        TEST(NativeSpecCheck, ACallAfterReturnIsCaught)
        {
            MockLogger<MockSink> logger;
            VM vm;

            // Kept with a retain, it is caught by its count; it is never called by the check
            const NativeDeclaration keep = declared(NativeSpec("none", {Param("(int)->any", Reads, CalledWith(declaredTypes(), DuringCall))}));
            const auto lines = checkNative(vm, "keep", keepsFunction, keep, 1);

            ASSERT_EQ(lines.size(), 1u) << joined(lines);
            EXPECT_NE(lines[0].find("DuringCall"), std::string::npos) << lines[0];
            EXPECT_NE(lines[0].find("is kept once the call returned"), std::string::npos) << lines[0];

            // What the spec denies, in a script: the function is called by a later native, once the
            // native that was given it returned
            vm.defineNative("keep", keepsFunction);
            vm.defineNative("fire", callsKept);
            EXPECT_EQ(vm.interpretFromText("var n = 0\nfun add(x) { n = n + x }\nkeep(add)\nfire()\n__dprint(n)\n"), InterpretResult::OK);
            EXPECT_EQ(vm.testOutput, "1\n");

            vm.releaseAndDelete(keptFunction);
            keptFunction = makeNoneValue();
        }

        TEST(NativeSpecCheck, AFunctionCalledByALaterCallIsCaught)
        {
            // Kept without a retain, its count shows nothing: the second call of the native, which
            // calls it, does
            MockLogger<MockSink> logger;
            VM vm;

            const NativeDeclaration relay = declared(NativeSpec("none", {Param("(int)->any", Reads, CalledWith(declaredTypes(), DuringCall))}));
            const auto lines = checkNative(vm, "relay", callsTheOneBefore, relay, 1);

            ASSERT_EQ(lines.size(), 1u) << joined(lines);
            EXPECT_NE(lines[0].find("DuringCall"), std::string::npos) << lines[0];
            EXPECT_NE(lines[0].find("by a later call of the native"), std::string::npos) << lines[0];
            EXPECT_TRUE(IS_NONE(storedUnretained));
        }

        TEST(NativeSpecCheck, AFunctionArgumentRunsInAScript)
        {
            // A native given a function is called from a script: its function is called, and what is
            // reached from its arguments is counted, as for any other
            MockLogger<MockSink> logger;
            VM vm;

            const NativeDeclaration stranger = declared(NativeSpec("none", {Param("[int]"), Param("(int,int)->any", Reads, CalledWith(elementsOf(0), DuringCall))}));
            const auto called = checkNative(vm, "stranger", callsWithAStranger, stranger, 1);

            ASSERT_EQ(called.size(), 1u) << joined(called);
            EXPECT_NE(called[0].find("CalledWith"), std::string::npos) << called[0];

            const NativeDeclaration keeps = declared(NativeSpec("none", {Param("[int]"), Param("(int)->any")}));
            const auto kept = checkNative(vm, "keeps", keepsListBesideAFunction, keeps, 1);

            ASSERT_EQ(kept.size(), 1u) << joined(kept);
            EXPECT_NE(kept[0].find("Keeps"), std::string::npos) << kept[0];

            for (const Value& list : keptLists)
                vm.releaseAndDelete(list);

            keptLists.clear();
        }

        TEST(NativeSpecCheck, TheNumbersOverloadEqualsTheGeneral)
        {
            // The worked example's last step: nativeSort and nativeSortNumbers on the same [int], [float]
            // and [int|float] lists, and a comparator recording what it is called with
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            const auto& algorithm = vm.nativeModules.at("algorithm");
            const NativeFn sort = algorithm.functions.at("sort");
            const NativeDeclaration& declaration = algorithm.declarations.at("sort");

            ASSERT_EQ(declaration.overloads.size(), 1u);

            for (uint32_t seed = 1; seed <= 5; ++seed)
            {
                const auto lines = checkNative(vm, "sort", sort, declaration, seed);
                EXPECT_TRUE(lines.empty()) << "seed " << seed << "\n" << joined(lines);
            }

            // Equal numbers keep their order in both, an int before a float of its value; so do an empty
            // list and a list of one
            std::vector<std::vector<Value>> sets;
            sets.push_back({listOf(vm, {makeIntValue(1), makeDoubleValue(1.0), makeIntValue(2), makeIntValue(1)})});
            sets.push_back({listOf(vm, {})});
            sets.push_back({listOf(vm, {makeIntValue(5)})});

            const auto lines = checkNativeOn(vm, "sort", sort, declaration, std::move(sets));
            EXPECT_TRUE(lines.empty()) << joined(lines);

            // An overload that answers otherwise is caught
            NativeDeclaration wrong = declaration;
            wrong.overloads[0].function = sortsDescending;

            const auto caught = checkNative(vm, "sort", sort, wrong, 1);

            ASSERT_FALSE(caught.empty());

            for (const auto& line : caught)
                EXPECT_EQ(line.rfind("sort@0 spec 0: ", 0), 0u) << line;
        }
    }
}
