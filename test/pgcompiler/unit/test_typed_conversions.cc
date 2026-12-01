#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/value_nanbox.h"
#include "Interpreter/typespec.h"
#include "ECS/entitysystem.h"

#include "../../mocklogger.h"

#include <string>

namespace pg
{
    namespace test
    {
        namespace
        {
            // A list of the values on `vm`
            Value listOf(VM& vm, std::initializer_list<Value> values)
            {
                Value list = vm.createVector();

                for (Value v : values)
                    vm.asVector(list)->fields.push_back(v);

                return list;
            }

            bool convert(VM& vm, Value& v, const std::string& type, std::string& error)
            {
                const TypeSpec* spec = internType(type);

                EXPECT_NE(spec, nullptr) << type;

                return spec and vm.convertValue(v, *spec, error);
            }
        }

        TEST(TypedConversions, IntToFloat)
        {
            VM vm;
            std::string error;

            Value v = makeIntValue(3);

            EXPECT_TRUE(convert(vm, v, "float", error)) << error;
            ASSERT_TRUE(IS_DOUBLE(v));
            EXPECT_EQ(AS_DOUBLE(v), 3.0);
        }

        TEST(TypedConversions, FloatToIntTruncates)
        {
            VM vm;
            std::string error;

            Value v = makeDoubleValue(-2.7);

            EXPECT_TRUE(convert(vm, v, "int", error)) << error;
            ASSERT_TRUE(IS_INT(v));
            EXPECT_EQ(AS_INT(v), -2);

            Value big = makeDoubleValue(1e20);

            EXPECT_FALSE(convert(vm, big, "int", error));
            EXPECT_EQ(error, "cannot convert float to int: past the int range");
        }

        TEST(TypedConversions, StringStaysString)
        {
            VM vm;
            std::string error;

            for (Value s : { vm.createString("ab"), vm.createString("a longer constant") })
            {
                const Value before = s;

                EXPECT_TRUE(convert(vm, s, "string", error)) << error;
                EXPECT_EQ(s, before);
            }
        }

        TEST(TypedConversions, Refusals)
        {
            VM vm;
            std::string error;

            Value s = vm.createString("5");
            EXPECT_FALSE(convert(vm, s, "int", error));
            EXPECT_EQ(error, "cannot convert string to int");

            Value b = makeBoolValue(true);
            EXPECT_FALSE(convert(vm, b, "int", error));
            EXPECT_EQ(error, "cannot convert bool to int");

            Value n = makeNoneValue();
            EXPECT_FALSE(convert(vm, n, "float", error));
            EXPECT_EQ(error, "cannot convert none to float");
        }

        TEST(TypedConversions, OptionalAndAny)
        {
            VM vm;
            std::string error;

            Value n = makeNoneValue();
            EXPECT_TRUE(convert(vm, n, "float?", error)) << error;
            EXPECT_TRUE(IS_NONE(n));

            for (Value v : { makeIntValue(1), vm.createString("x"), makeNoneValue(), makeBoolValue(false) })
            {
                const Value before = v;

                EXPECT_TRUE(convert(vm, v, "any", error)) << error;
                EXPECT_EQ(v, before);
            }
        }

        TEST(TypedConversions, ListInPlace)
        {
            VM vm;
            std::string error;

            Value list = listOf(vm, { makeIntValue(1), makeDoubleValue(2.5) });
            const Value before = list;

            EXPECT_TRUE(convert(vm, list, "[float]", error)) << error;
            EXPECT_EQ(list, before);
            EXPECT_EQ(vm.asVector(list)->fields[0], makeDoubleValue(1.0));
            EXPECT_EQ(vm.asVector(list)->fields[1], makeDoubleValue(2.5));
        }

        TEST(TypedConversions, ListElementError)
        {
            VM vm;
            std::string error;

            Value list = listOf(vm, { makeDoubleValue(1.0), vm.createString("x") });

            EXPECT_FALSE(convert(vm, list, "[float]", error));
            EXPECT_EQ(error, "element 1: cannot convert string to float");

            Value notList = makeIntValue(4);

            EXPECT_FALSE(convert(vm, notList, "[float]", error));
            EXPECT_EQ(error, "cannot convert int to [float]");
        }

        TEST(TypedConversions, NestedList)
        {
            VM vm;
            std::string error;

            Value inner1 = listOf(vm, { makeIntValue(1) });
            Value inner2 = listOf(vm, { makeDoubleValue(2.5) });
            Value outer = listOf(vm, { inner1, inner2 });

            EXPECT_TRUE(convert(vm, outer, "[[float]]", error)) << error;
            EXPECT_EQ(vm.asVector(inner1)->fields[0], makeDoubleValue(1.0));
            EXPECT_EQ(vm.asVector(inner2)->fields[0], makeDoubleValue(2.5));
        }

        namespace
        {
            // Every error logged while it is registered, in order: a handler's runtimeError logs its
            // message, and the dispatch loop the lines it stopped at after, as a second entry
            std::string loggedErrors;

            struct ErrorCollector : public Logger::LogSink
            {
                virtual void processLog(const Logger::Info& info) override
                {
                    if (info.level == Logger::InfoLevel::error)
                        loggedErrors += info.message + "\n";
                }
            };

            // What a script stopped on at a level, read before the ECS logs its own goodbyes
            std::string errorAt(const std::string& source, VmOptimizationLevel level, InterpretResult expected = InterpretResult::RUNTIME_ERROR)
            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                EXPECT_EQ(vm.interpretFromText(source), expected) << source;

                return loggedErrors;
            }

            // The message must be the same at O0 and O3
            void expectError(const std::string& source, const std::string& text, InterpretResult expected = InterpretResult::RUNTIME_ERROR)
            {
                for (auto level : { VmOptimizationLevel::O0, VmOptimizationLevel::O3 })
                {
                    const std::string message = errorAt(source, level, expected);

                    EXPECT_NE(message.find(text), std::string::npos) << source << "\n" << message;
                }
            }

            // The bytecode of every function of a script, as the disassembler prints it
            std::string bytecodeOf(const std::string& source)
            {
                MockLogger<TerminalSink> logger;

                VM vm;
                vm.printFinalBytecode = true;

                testing::internal::CaptureStdout();
                vm.interpretFromText(source);

                return testing::internal::GetCapturedStdout();
            }
        }

        TEST(TypedConversions, StringToFloatParameter)
        {
            expectError("fun f(x: float) { }\nf(\"a\")\n", "cannot convert string to float");
        }

        TEST(TypedConversions, FallingOffATypedFunction)
        {
            expectError("fun f(): int { }\nf()\n", "cannot convert none to int");
        }

        TEST(TypedConversions, OneListTwoTypes)
        {
            expectError("fun f(xs: [float], ys: [int]) { }\nvar l = [1]\nf(l, l)\n", "the same list is 'xs: [float]' and 'ys: [int]'");
        }

        TEST(TypedConversions, ListElementInAScript)
        {
            expectError("fun f(xs: [float]) { }\nf([1.0, \"x\"])\n", "element 1: cannot convert string to float");
        }

        TEST(TypedConversions, CompileErrors)
        {
            expectError("fun g() { native fun f(a: int) { } }\n", "native is for a top-level fun: f", InterpretResult::COMPILE_ERROR);
            expectError("native fun f(a) { }\n", "parameter 'a' of native fun 'f' needs a type", InterpretResult::COMPILE_ERROR);
            expectError("fun g() { var s: string }\n", "a specified var needs a value: s", InterpretResult::COMPILE_ERROR);
            expectError("constexpr t: [int] = []\n", "a constexpr takes no type: t", InterpretResult::COMPILE_ERROR);
        }

        TEST(TypedConversions, ATypedVarInAFoldableLoopStillConverts)
        {
            // StaticLoopEvaluation would run this loop at compile time with no conversion at all
            expectError("for (var i = 0; i < 2; i++) { var b: string = i }\n__dprint(\"done\")\n", "cannot convert int to string");
        }

        TEST(TypedConversions, NoSpecifiersNoNewOps)
        {
            const std::string plain = bytecodeOf("fun f(a) { var b = a + 1\nreturn b }\nf(1)\n");

            EXPECT_NE(plain.find("OP_Return"), std::string::npos) << plain;
            EXPECT_EQ(plain.find("OP_Convert"), std::string::npos) << plain;
            EXPECT_EQ(plain.find("OP_Check_Distinct"), std::string::npos) << plain;

            // The same function typed does carry them: the check above can see them
            const std::string typed = bytecodeOf("fun f(a: int) { var b: int = a + 1\nreturn b }\nf(1)\n");

            EXPECT_NE(typed.find("OP_Convert"), std::string::npos) << typed;
        }
    }
}
