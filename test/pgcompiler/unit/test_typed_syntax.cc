#include "gtest/gtest.h"

#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"

#include "../../mocklogger.h"

#include <memory>
#include <string>

namespace pg
{
    namespace test
    {
        namespace
        {
            struct Parsed
            {
                std::queue<StatementPtr> statements;
                bool hasError = false;
            };

            Parsed parseSource(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());

                Parsed parsed;
                parsed.statements = parser.parse();
                parsed.hasError = parser.hasError();

                return parsed;
            }

            template <typename T>
            std::shared_ptr<T> firstAs(const std::string& source, AstKind kind)
            {
                auto parsed = parseSource(source);

                EXPECT_FALSE(parsed.hasError) << source;
                EXPECT_FALSE(parsed.statements.empty()) << source;

                if (parsed.statements.empty())
                    return nullptr;

                auto first = parsed.statements.front();

                EXPECT_EQ(first->kind(), kind) << source;

                if (first->kind() != kind)
                    return nullptr;

                return std::static_pointer_cast<T>(first);
            }
        }

        TEST(TypedSyntax, ParameterAndReturnTypes)
        {
            auto f = firstAs<FunctionStatement>("fun f(a: int, b, c: [float]): float { return a }", AstKind::FunctionStatement);
            ASSERT_NE(f, nullptr);

            ASSERT_EQ(f->parameterTypes.size(), 3u);
            ASSERT_NE(f->parameterTypes[0], nullptr);
            EXPECT_EQ(f->parameterTypes[0]->text(), "int");
            EXPECT_EQ(f->parameterTypes[1], nullptr);
            ASSERT_NE(f->parameterTypes[2], nullptr);
            EXPECT_EQ(f->parameterTypes[2]->text(), "[float]");

            ASSERT_NE(f->returnType, nullptr);
            EXPECT_EQ(f->returnType->text(), "float");
            EXPECT_FALSE(f->isNative);
            EXPECT_EQ(f->parameters.size(), 3u);
        }

        TEST(TypedSyntax, NativeFun)
        {
            auto f = firstAs<FunctionStatement>("native fun step(dt: float) { }", AstKind::FunctionStatement);
            ASSERT_NE(f, nullptr);

            EXPECT_TRUE(f->isNative);
            ASSERT_EQ(f->parameterTypes.size(), 1u);
            EXPECT_EQ(f->parameterTypes[0]->text(), "float");
        }

        TEST(TypedSyntax, VarAndConstTypes)
        {
            auto pi = firstAs<VariableStatement>("var pi: float = 0", AstKind::VariableStatement);
            ASSERT_NE(pi, nullptr);
            ASSERT_NE(pi->type, nullptr);
            EXPECT_EQ(pi->type->text(), "float");

            auto xs = firstAs<VariableStatement>("const xs: [int] = []", AstKind::VariableStatement);
            ASSERT_NE(xs, nullptr);
            ASSERT_NE(xs->type, nullptr);
            EXPECT_EQ(xs->type->text(), "[int]");
            EXPECT_TRUE(xs->isConst);

            auto plain = firstAs<VariableStatement>("var x = 1", AstKind::VariableStatement);
            ASSERT_NE(plain, nullptr);
            EXPECT_EQ(plain->type, nullptr);
        }

        TEST(TypedSyntax, BadTypeIsAParseError)
        {
            MockLogger<MockSink> logger;

            EXPECT_TRUE(parseSource("var x: flaot = 1").hasError);
        }

        TEST(TypedSyntax, NativeNeedsFun)
        {
            MockLogger<MockSink> logger;

            EXPECT_TRUE(parseSource("native var x = 1").hasError);
        }

        TEST(TypedSyntax, ColonsThatAreNotTypes)
        {
            EXPECT_NE(firstAs<ForInStatement>("for (var j : xs) { }", AstKind::ForInStatement), nullptr);
            EXPECT_NE(firstAs<ForStatement>("for (var i = 0; i < 3; i++) { }", AstKind::ForStatement), nullptr);
            EXPECT_NE(firstAs<VariableStatement>("var t = {x: 1, y: [2]}", AstKind::VariableStatement), nullptr);

            auto f = firstAs<FunctionStatement>("fun f(a) { return a }", AstKind::FunctionStatement);
            ASSERT_NE(f, nullptr);
            ASSERT_EQ(f->parameterTypes.size(), 1u);
            EXPECT_EQ(f->parameterTypes[0], nullptr);
            EXPECT_EQ(f->returnType, nullptr);
        }
    }
}
