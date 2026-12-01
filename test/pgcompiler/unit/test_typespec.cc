#include "gtest/gtest.h"

#include "Interpreter/typespec.h"

#include <string>

namespace pg
{
    namespace test
    {
        TEST(TypeSpec, ParsesScalars)
        {
            for (const std::string name : { "int", "float", "bool", "string", "any" })
            {
                std::string error;
                auto type = parseTypeText(name, &error);

                ASSERT_NE(type, nullptr) << name << ": " << error;
                EXPECT_EQ(type->text(), name);
                EXPECT_EQ(type->depth(), 0);
            }
        }

        TEST(TypeSpec, ParsesNested)
        {
            EXPECT_EQ(parseTypeText("[ float ]")->text(), "[float]");
            EXPECT_EQ(parseTypeText("{int}?")->text(), "{int}?");
            EXPECT_TRUE(parseTypeText("{int}?")->optional);

            auto nested = parseTypeText("[[float]]");
            ASSERT_NE(nested, nullptr);
            EXPECT_EQ(nested->depth(), 2);
            EXPECT_EQ(nested->text(), "[[float]]");

            auto optionalElement = parseTypeText("[float?]");
            ASSERT_NE(optionalElement, nullptr);
            EXPECT_FALSE(optionalElement->optional);
            ASSERT_NE(optionalElement->element, nullptr);
            EXPECT_TRUE(optionalElement->element->optional);
            EXPECT_EQ(optionalElement->element->kind, TypeSpec::Kind::Float);
        }

        TEST(TypeSpec, RefusesUnknownAndDeep)
        {
            std::string error;

            EXPECT_EQ(parseTypeText("flaot", &error), nullptr);
            EXPECT_EQ(error, "unknown type 'flaot'");

            EXPECT_EQ(parseTypeText("[[[int]]]", &error), nullptr);
            EXPECT_EQ(error, "types nest at most two levels: [[[int]]]");

            EXPECT_EQ(parseTypeText("", &error), nullptr);
            EXPECT_EQ(error, "a type is expected");

            EXPECT_EQ(parseTypeText("[", &error), nullptr);
            EXPECT_EQ(error, "a type is expected");
        }

        TEST(TypeSpec, AnyOptionalIsAny)
        {
            auto type = parseTypeText("any?");

            ASSERT_NE(type, nullptr);
            EXPECT_EQ(type->text(), "any");
        }

        TEST(TypeSpec, InternSharesOneSpec)
        {
            EXPECT_EQ(internType("[float]"), internType("[float]"));
            EXPECT_NE(internType("int"), internType("float"));
            EXPECT_EQ(internType("[float]")->text(), "[float]");
        }
    }
}
