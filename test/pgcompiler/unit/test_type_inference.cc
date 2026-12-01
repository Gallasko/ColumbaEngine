#include "gtest/gtest.h"

#include "Compiler/ast/analysis/types.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Interpreter/typespec.h"

#include "../../mocklogger.h"

#include <string>

namespace pg
{
    namespace test
    {
        using namespace pg::ast::analysis;

        // ---------------------------------------------------------------------------------------
        // The lattice
        // ---------------------------------------------------------------------------------------

        TEST(TypeLattice, TextOfScalarsAndUnions)
        {
            EXPECT_EQ(Type::of(Type::Int).text(), "int");
            EXPECT_EQ(Type::of(Type::Int | Type::Float).text(), "int|float");
            EXPECT_EQ(Type::of(Type::Float | Type::None).text(), "float?");
            EXPECT_EQ(Type::of(Type::None).text(), "none");
            EXPECT_EQ(Type::of(Type::Int | Type::Float | Type::None).text(), "int|float|none");
            EXPECT_EQ(Type().text(), "nothing");
        }

        TEST(TypeLattice, FromSpec)
        {
            EXPECT_EQ(Type::fromSpec(*parseTypeText("[float]")).text(), "[float]");
            EXPECT_EQ(Type::fromSpec(*parseTypeText("{int}?")).text(), "{int}?");
            EXPECT_EQ(Type::fromSpec(*parseTypeText("any")).text(), "unknown");
        }

        TEST(TypeLattice, JoinMergesElements)
        {
            const Type ints = Type::listOf(Type::of(Type::Int));
            const Type floats = Type::listOf(Type::of(Type::Float));

            EXPECT_EQ(ints.join(floats).text(), "[int|float]");
            EXPECT_EQ(Type::of(Type::Int).join(Type::of(Type::None)).text(), "int?");
            EXPECT_TRUE(ints.join(ints) == ints);
        }

        TEST(TypeLattice, IsOne)
        {
            EXPECT_TRUE(Type::of(Type::Float | Type::None).isOne());
            EXPECT_TRUE(Type::listOf(Type::of(Type::Float)).isOne());
            EXPECT_FALSE(Type::of(Type::Int | Type::Float).isOne());
            EXPECT_FALSE(Type::of(Type::Unknown).isOne());
            EXPECT_FALSE(Type::listOf(Type::of(Type::Unknown)).isOne());
        }

        TEST(TypeLattice, DepthCap)
        {
            const Type deep = Type::listOf(Type::listOf(Type::listOf(Type::of(Type::Int))));

            EXPECT_EQ(deep.join(deep).text(), "[[unknown]]");
        }

        TEST(TypeLattice, Signatures)
        {
            auto abs = parseSignature("int(int)|float(float)");
            ASSERT_TRUE(abs.has_value());
            ASSERT_EQ(abs->overloads.size(), 2u);
            EXPECT_EQ(abs->overloads[1].result.text(), "float");
            EXPECT_EQ(abs->overloads[0].parameters[0].text(), "int");

            auto atan2 = parseSignature("float(float, float)");
            ASSERT_TRUE(atan2.has_value());
            EXPECT_EQ(atan2->overloads[0].parameters.size(), 2u);

            auto print = parseSignature("none(any)");
            ASSERT_TRUE(print.has_value());
            EXPECT_EQ(print->overloads[0].result.text(), "none");

            EXPECT_FALSE(parseSignature("float(").has_value());
            EXPECT_FALSE(parseSignature("flaot(int)").has_value());
        }

        // ---------------------------------------------------------------------------------------
        // Natives declare their types
        // ---------------------------------------------------------------------------------------

        TEST(NativeSignatures, ModulesDeclareTheirs)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            // From the registered modules, with no import run
            EXPECT_EQ(vm.nativeSignatureOf("sqrt"), "float(float)");
            EXPECT_EQ(vm.nativeSignatureOf("abs"), "int(int)|float(float)");
            EXPECT_EQ(vm.nativeSignatureOf("len"), "int(any)");
            EXPECT_EQ(vm.nativeSignatureOf("toString"), "string(any)");
            EXPECT_EQ(vm.nativeSignatureOf("print"), "none(any)");
        }

        TEST(NativeSignatures, GlobalsDeclareTheirs)
        {
            VM vm;

            vm.defineNative("twice", [](VM*, int, Value* args) -> Value { return makeIntValue(AS_INT(args[0]) * 2); }, "int(int)");

            EXPECT_EQ(vm.nativeSignatureOf("twice"), "int(int)");
            EXPECT_EQ(vm.nativeSignatureOf("nope"), "");
        }

        TEST(NativeSignatures, EverySignatureParses)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            for (const std::string name : { "sqrt", "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "abs", "toFloat", "toInt", "len", "toString", "print" })
            {
                const std::string signature = vm.nativeSignatureOf(name);

                EXPECT_NE(signature, "") << name;
                EXPECT_TRUE(parseSignature(signature).has_value()) << name << ": " << signature;
            }
        }
    }
}
