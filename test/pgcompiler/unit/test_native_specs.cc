#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/native_spec.h"
#include "Compiler/ast/analysis/native_facts.h"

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
    }
}
