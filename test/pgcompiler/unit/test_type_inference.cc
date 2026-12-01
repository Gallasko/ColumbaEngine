#include "gtest/gtest.h"

#include "Compiler/ast/analysis/types.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/pass/program_view.h"
#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"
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

        // ---------------------------------------------------------------------------------------
        // The typer
        // ---------------------------------------------------------------------------------------

        namespace
        {
            // A source parsed and typed: what one of its functions was typed as
            struct Typed
            {
                MockLogger<MockSink> logger;
                EntitySystem ecs;
                VM vm;
                std::queue<StatementPtr> statements;
                std::unique_ptr<ast::ProgramView> program;
                std::unique_ptr<ProgramTypes> types;
                const FunctionTypes* f = nullptr;

                Typed(const std::string& source, const std::string& name)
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

                        if (s and s->kind() == AstKind::FunctionStatement and std::static_pointer_cast<FunctionStatement>(s)->name.text == name)
                            f = &types->typeOf(*std::static_pointer_cast<FunctionStatement>(s), {});
                    }

                    EXPECT_NE(f, nullptr) << name;
                }

                std::string local(const std::string& name) const
                {
                    const auto it = f->locals.find(name);

                    return it == f->locals.end() ? "<no local " + name + ">" : it->second.text();
                }

                std::string returns() const { return f->returns.text(); }
            };

            const std::string computePiTyped =
                "fun computePi(iterations: int): float\n"
                "{\n"
                "    var pi: float = 0\n"
                "    var i = 0\n"
                "    while (i < iterations)\n"
                "    {\n"
                "        var term = 1.0 / (2 * i + 1)\n"
                "        var even = i - (i / 2) * 2\n"
                "        if (even == 0)\n"
                "            pi = pi + term\n"
                "        if (even == 1)\n"
                "            pi = pi - term\n"
                "        i = i + 1\n"
                "    }\n"
                "    return 4 * pi\n"
                "}\n";

            const std::string multiply =
                "fun multiply(A: [float], B: [float], C: [float], n: int)\n"
                "{\n"
                "    var i = 0\n"
                "    while (i < n)\n"
                "    {\n"
                "        var j = 0\n"
                "        while (j < n)\n"
                "        {\n"
                "            var s = 0.0\n"
                "            var k = 0\n"
                "            while (k < n)\n"
                "            {\n"
                "                s = s + A[i * n + k] * B[k * n + j]\n"
                "                k = k + 1\n"
                "            }\n"
                "            C[i * n + j] = s\n"
                "            j = j + 1\n"
                "        }\n"
                "        i = i + 1\n"
                "    }\n"
                "}\n";
        }

        TEST(TypeInference, ComputePiTyped)
        {
            Typed t(computePiTyped, "computePi");
            EXPECT_EQ(t.local("pi"), "float");
            EXPECT_EQ(t.local("i"), "int");
            EXPECT_EQ(t.local("term"), "float");
            EXPECT_EQ(t.local("even"), "int");
            EXPECT_EQ(t.returns(), "float");
        }

        TEST(TypeInference, ComputePiUntypedIsAUnion)
        {
            std::string untyped = computePiTyped;
            untyped.replace(untyped.find("iterations: int): float"), std::string("iterations: int): float").size(), "iterations)");
            untyped.replace(untyped.find("var pi: float = 0"), std::string("var pi: float = 0").size(), "var pi = 0");

            Typed t(untyped, "computePi");
            EXPECT_EQ(t.local("pi"), "int|float");
            EXPECT_EQ(t.local("i"), "int");
        }

        TEST(TypeInference, ALoopWidensOnItsSecondRound)
        {
            Typed t("fun f() { var a = 0\nfor (var i = 0; i < 3; i++) { a = a + 0.5 }\nreturn a }\n", "f");
            EXPECT_EQ(t.returns(), "int|float");
        }

        TEST(TypeInference, BreakCarriesItsType)
        {
            Typed t("fun f(k: int) { var x = 0\nwhile (k < 3) { if (k == 1) { x = 1.5\nbreak }\nx = 2\nk++ }\nreturn x }\n", "f");
            EXPECT_EQ(t.returns(), "int|float");
        }

        TEST(TypeInference, InnerBlockShadows)
        {
            Typed t("fun f() { var x = 1\n{ var x = \"s\" }\nreturn x }\n", "f");
            EXPECT_EQ(t.returns(), "int");
        }

        TEST(TypeInference, MatmulReadsAreOptional)
        {
            Typed t(multiply, "multiply");
            EXPECT_EQ(t.local("s"), "float");
            EXPECT_EQ(t.local("k"), "int");

            Typed g("fun g(A: [float], i: int) { var a = A[i]\nreturn a }\n", "g");
            EXPECT_EQ(g.local("a"), "float?");
        }

        TEST(TypeInference, NarrowingOnNone)
        {
            Typed t("fun f(g: {[int]}, k: int) { var c = 0\nvar cell = g[k]\nif (cell != none) { for (var j : cell) { c = c + j } }\nreturn c }\n", "f");
            EXPECT_EQ(t.local("j"), "int");
            EXPECT_EQ(t.local("cell"), "[int]?");
            EXPECT_EQ(t.returns(), "int");
        }

        TEST(TypeInference, SitesTakeTheirWrites)
        {
            Typed t("fun f(n: int) { var xs = []\nfor (var i = 0; i < n; i++) { xs.push(i * 0.5) }\nvar t = 0.0\nfor (var x : xs) { t = t + x }\nreturn t }\n", "f");
            EXPECT_EQ(t.local("x"), "float");
            EXPECT_EQ(t.returns(), "float");
        }

        TEST(TypeInference, AListInATableSeesLaterPushes)
        {
            Typed t("fun f(k: int) { var grid = {}\nvar cell = grid[k]\nif (cell == none) { cell = []\ngrid[k] = cell }\ncell.push(3)\nvar back = grid[k]\nreturn back }\n", "f");
            EXPECT_EQ(t.returns(), "[int]?");
        }

        TEST(TypeInference, AndOrJoin)
        {
            Typed t("fun f() { var v = 1 and 2.5\nreturn v }\n", "f");
            EXPECT_EQ(t.returns(), "int|float");
        }

        TEST(TypeInference, AnEscapedListIsUnknown)
        {
            Typed t("var keep = 0\nfun f() { var xs = [1]\nkeep = xs\nvar y = xs[0]\nreturn y }\n", "f");
            EXPECT_EQ(t.returns(), "unknown");
        }

        // ---------------------------------------------------------------------------------------
        // Calls
        // ---------------------------------------------------------------------------------------

        namespace
        {
            const CallFact* callNamed(const FunctionTypes& f, const std::string& name)
            {
                for (const auto& c : f.calls)
                    if (c.name == name)
                        return &c;

                return nullptr;
            }
        }

        TEST(TypeInference, NativeResults)
        {
            Typed t("fun f(x: float, n: int) { var a = sqrt(x)\nvar b = abs(n)\nvar c = abs(x)\nvar d = len([1])\nreturn a }\n", "f");
            EXPECT_EQ(t.local("a"), "float");
            EXPECT_EQ(t.local("b"), "int");
            EXPECT_EQ(t.local("c"), "float");
            EXPECT_EQ(t.local("d"), "int");
        }

        TEST(TypeInference, ScriptCalleesAreSpecialized)
        {
            Typed t("fun key(a, b) { return a * 10000 + b }\nfun f(x: int, y: float) { var k = key(x, x)\nvar m = key(x, y)\nreturn k }\n", "f");
            EXPECT_EQ(t.local("k"), "int");
            EXPECT_EQ(t.local("m"), "float");
            EXPECT_EQ(t.types->all().size(), 3u);
        }

        TEST(TypeInference, RecursionNeedsAReturnType)
        {
            Typed bare("fun r(n: int) { if (n < 1) { return 0 }\nreturn r(n - 1) }\n", "r");
            EXPECT_TRUE(bare.f->recursive);

            Typed typed("fun r(n: int): int { if (n < 1) { return 0 }\nreturn r(n - 1) }\n", "r");
            EXPECT_FALSE(typed.f->recursive);
            EXPECT_EQ(typed.returns(), "int");
        }

        TEST(TypeInference, CallFacts)
        {
            Typed t("var h = 5\nfun g(x) { return x }\ng = 7\nfun f(p) { var a = g(1)\nvar b = nope(1)\nvar c = p(1)\nreturn a }\n", "f");

            const CallFact* g = callNamed(*t.f, "g");
            ASSERT_NE(g, nullptr);
            EXPECT_EQ(g->what, CallFact::What::Unknown);
            EXPECT_EQ(g->why, "is not a function it can compile");

            const CallFact* nope = callNamed(*t.f, "nope");
            ASSERT_NE(nope, nullptr);
            EXPECT_EQ(nope->what, CallFact::What::Unknown);
            EXPECT_EQ(nope->why, "has no signature");

            const CallFact* p = callNamed(*t.f, "p");
            ASSERT_NE(p, nullptr);
            EXPECT_EQ(p->what, CallFact::What::Value);
        }

        TEST(TypeInference, PopAndPush)
        {
            Typed t("fun f() { var xs = [1.5]\nvar a = pop(xs)\nxs.push(2.5)\nreturn a }\n", "f");
            EXPECT_EQ(t.returns(), "float?");
        }

        TEST(TypeInference, TypedWritesAreRecorded)
        {
            Typed t("fun f(xs: [float]) { xs.push(1)\nxs[0] = 2.5 }\n", "f");
            ASSERT_EQ(t.f->typedWrites.size(), 2u);

            // In the order written
            bool sawInt = false;

            for (const auto& w : t.f->typedWrites)
            {
                EXPECT_EQ(w.element.text(), "float");
                sawInt = sawInt or w.written.text() == "int";
            }

            EXPECT_TRUE(sawInt);
        }

        TEST(TypeInference, GlobalsRead)
        {
            Typed t("import \"math\"\nconst R = 40.0\nvar w = 3\nfun f() { var a = R * 2\nvar b = PI\nvar c = w\nreturn a }\n", "f");
            EXPECT_EQ(t.local("a"), "float");
            EXPECT_EQ(t.local("b"), "float");
            EXPECT_EQ(t.local("c"), "unknown");
        }
    }
}
