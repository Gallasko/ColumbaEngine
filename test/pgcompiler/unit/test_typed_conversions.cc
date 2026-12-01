#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/value_nanbox.h"
#include "Interpreter/typespec.h"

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
    }
}
