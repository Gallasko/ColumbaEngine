#include "gtest/gtest.h"

#include "Compiler/ast/analysis/types.h"
#include "Compiler/ast/analysis/native_facts.h"
#include "Compiler/ast/analysis/typer.h"
#include "Compiler/ast/analysis/ssa.h"
#include "Compiler/ast/pass/program_view.h"
#include "Compiler/ast/pass/type_inference.h"
#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"
#include "Interpreter/statement.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Interpreter/typespec.h"
#include "Helpers/algorithmmodule.h"

#include "../../mocklogger.h"

#include <algorithm>
#include <functional>
#include <optional>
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

        // ---------------------------------------------------------------------------------------
        // Natives declare their types
        // ---------------------------------------------------------------------------------------

        namespace
        {
            // A native's shapes as the signature strings wrote them: "int(int)|float(float)", "" for none
            std::string signatureText(const VM* vm, const std::string& name)
            {
                std::string out;
                const NativeFacts facts(vm);

                for (const NativeShape& shape : facts.shapes(name))
                {
                    std::string parameters;

                    for (const Type& parameter : shape.parameters)
                        parameters += (parameters.empty() ? "" : ", ") + parameter.text();

                    out += (out.empty() ? "" : "|") + shape.result.text() + "(" + parameters + (shape.variadic ? "...)" : ")");
                }

                return out;
            }
        }

        TEST(NativeSignatures, ModulesDeclareTheirs)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            // From the registered modules, with no import run
            EXPECT_EQ(signatureText(&vm, "sqrt"), "float(float)");
            EXPECT_EQ(signatureText(&vm, "abs"), "int(int)|float(float)");
            EXPECT_EQ(signatureText(&vm, "len"), "int([unknown])|int(unknown)");
            EXPECT_EQ(signatureText(&vm, "toString"), "string(unknown)");
            EXPECT_EQ(signatureText(&vm, "print"), "none(unknown...)");
        }

        TEST(NativeSignatures, GlobalsDeclareTheirs)
        {
            VM vm;

            vm.defineNative("twice", [](VM*, int, Value* args) -> Value { return makeIntValue(AS_INT(args[0]) * 2); }, {NativeSpec("int", {Param("int")})});

            EXPECT_EQ(signatureText(&vm, "twice"), "int(int)");
            EXPECT_EQ(signatureText(&vm, "nope"), "");
        }

        TEST(NativeSignatures, EverySignatureParses)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            for (const std::string name : { "sqrt", "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "abs", "toFloat", "toInt", "len", "toString", "print" })
            {
                const NativeDeclaration* declaration = vm.nativeDeclarationOf(name);

                ASSERT_NE(declaration, nullptr) << name;
                const NativeFacts facts(&vm);
                EXPECT_EQ(facts.shapes(name).size(), declaration->specs.size()) << name;
            }
        }

        namespace
        {
            // A value of each kind a probe gives, made new for each call: what a native writes into one
            // is never seen by the next
            const std::vector<std::string> probeKinds = {"int", "float", "bool", "string", "none", "list", "table", "function"};

            Value probeValue(VM& vm, const std::string& kind)
            {
                if (kind == "int")
                    return makeIntValue(3);

                if (kind == "float")
                    return makeDoubleValue(2.5);

                if (kind == "bool")
                    return makeBoolValue(true);

                if (kind == "string")
                    return vm.createString("ab");

                if (kind == "list")
                {
                    Value list = vm.createVector();
                    vm.asVector(list)->fields.push_back(makeIntValue(1));
                    vm.asVector(list)->fields.push_back(makeIntValue(2));
                    return list;
                }

                if (kind == "table")
                {
                    Value table = vm.createTable();
                    vm.asInstance(table)->setField("a", makeIntValue(1), &vm);
                    return table;
                }

                if (kind == "function")
                    return vm.createNativeFunction([](VM*, int, Value*) -> Value { return makeNoneValue(); });

                return makeNoneValue();
            }

            Type probeType(const std::string& kind)
            {
                if (kind == "int")
                    return Type::of(Type::Int);

                if (kind == "float")
                    return Type::of(Type::Float);

                if (kind == "bool")
                    return Type::of(Type::Bool);

                if (kind == "string")
                    return Type::of(Type::String);

                if (kind == "list")
                    return Type::listOf(Type::of(Type::Int));

                if (kind == "table")
                    return Type::tableOf(Type::of(Type::Int));

                if (kind == "function")
                    return Type::of(Type::Function);

                return Type::of(Type::None);
            }

            // The kind of a value, as a type's kinds read it
            uint16_t kindOfValue(VM& vm, Value v)
            {
                (void)vm;

                if (IS_INT(v))
                    return Type::Int;

                if (IS_DOUBLE(v))
                    return Type::Float;

                if (IS_BOOL(v))
                    return Type::Bool;

                if (IS_STRING(v))
                    return Type::String;

                if (IS_NONE(v))
                    return Type::None;

                if (IS_VECTOR(v))
                    return Type::List;

                if (IS_INSTANCE(v))
                    return Type::Table;

                if (IS_NAT_FUNC(v) or IS_CLOSURE(v) or IS_BOUND_METHOD(v))
                    return Type::Function;

                return 0;
            }

            // Every way of giving `fn` arguments of the probe kinds, `count` of them: each call either
            // raises, or gives what one of the shapes taking those arguments gives. What breaks it is told
            void probeNative(VM& vm, const std::string& name, const NativeFn& fn, const std::vector<NativeShape>& shapes, std::vector<std::string>& broken)
            {
                size_t most = 0;

                for (const NativeShape& shape : shapes)
                    most = std::max(most, shape.parameters.size() + (shape.variadic ? 1 : 0));

                // One past the most a shape takes, a few at most: 8^4 calls
                most = std::min<size_t>(most + 1, 4);

                for (size_t count = 0; count <= most; ++count)
                {
                    size_t combinations = 1;

                    for (size_t i = 0; i < count; ++i)
                        combinations *= probeKinds.size();

                    for (size_t combination = 0; combination < combinations; ++combination)
                    {
                        std::vector<std::string> kinds;
                        std::vector<Type> types;

                        for (size_t i = 0, rest = combination; i < count; ++i, rest /= probeKinds.size())
                        {
                            kinds.push_back(probeKinds[rest % probeKinds.size()]);
                            types.push_back(probeType(kinds.back()));
                        }

                        std::optional<Type> expected;

                        for (const NativeShape& shape : shapes)
                        {
                            if (auto result = ProgramTypes::instantiate(shape, types))
                                expected = expected ? expected->join(*result) : *result;
                        }

                        std::vector<Value> args;

                        for (const auto& kind : kinds)
                            args.push_back(probeValue(vm, kind));

                        std::optional<Value> result;

                        try
                        {
                            result = fn(&vm, static_cast<int>(args.size()), args.data());
                        }
                        catch (...)
                        {
                        }

                        if (result)
                        {
                            const uint16_t kind = kindOfValue(vm, *result);
                            const bool fits = expected and ((expected->kinds & (Type::Unknown | Type::Variable)) or (expected->kinds & kind));

                            if (not fits)
                            {
                                std::string given;

                                for (const auto& k : kinds)
                                    given += (given.empty() ? "" : ", ") + k;

                                broken.push_back(name + "(" + given + ") gave " + Type::of(kind).text() + ", " + (expected ? "its shapes give " + expected->text() : "no shape takes it"));
                            }

                            vm.releaseAndDelete(*result);
                        }

                        for (const Value& arg : args)
                            vm.releaseAndDelete(arg);
                    }
                }
            }
        }

        // The typer types a call whose arguments are unknown, or a union, by the shapes they may fit
        // (resultWhenReturning): it reads a call that returned as one through a shape that takes what it
        // was given. So every native with specs raises on arguments no shape takes, and gives what its
        // shapes say on those they take
        TEST(NativeSignatures, ANativeRaisesOutsideItsShapes)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            std::vector<std::string> broken;
            size_t probed = 0;

            auto probe = [&](const std::string& name, const NativeFn& fn, const std::vector<NativeSpec>& specs) {
                std::vector<NativeShape> shapes;

                for (const NativeSpec& spec : specs)
                {
                    if (auto shape = parseSpec(spec))
                        shapes.push_back(*shape);
                }

                if (shapes.empty())
                    return;

                ++probed;
                probeNative(vm, name, fn, shapes, broken);
            };

            for (const auto& [module, data] : vm.nativeModules)
            {
                for (const auto& [name, declaration] : data.declarations)
                {
                    const auto fn = data.functions.find(name);

                    if (fn != data.functions.end())
                        probe(module + "." + name, fn->second, declaration.specs);
                }
            }

            for (const auto& builtin : AlgorithmModule::listMethodBuiltins())
                probe(builtin.name, builtin.function, builtin.specs);

            EXPECT_GT(probed, 40u);

            std::string told;

            for (const auto& b : broken)
                told += b + "\n";

            EXPECT_TRUE(broken.empty()) << broken.size() << " calls break their specs:\n" << told;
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

                Typed(const std::string& source, const std::string& name, const std::function<void(VM&)>& setup = {})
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

        TEST(TypeInference, ANativeGivenUnknownsGivesWhatItsShapesGive)
        {
            // It raises on what no shape takes, so a call that returned went through one that does
            Typed unknowns("import \"string\"\nfun f(a, b) { var i = indexOf(a, b)\nreturn i + 6 }\n", "f");
            EXPECT_EQ(unknowns.local("i"), "int");
            EXPECT_EQ(unknowns.returns(), "int");

            // A union: the shapes one of its kinds fits (a string fits neither of abs's)
            Typed unions("fun f(c: bool) { var x = 1\nif (c) { x = \"s\" }\nreturn abs(x) }\n", "f");
            EXPECT_EQ(unions.returns(), "int|float");

            // The call still does not compile to a typed one
            const CallFact* fact = callNamed(*unknowns.f, "indexOf");
            ASSERT_NE(fact, nullptr);
            EXPECT_EQ(fact->reason, "does not take (unknown, unknown)");
        }

        TEST(TypeInference, ANativeGivenUnknownsKeepsWhatIsNotPlain)
        {
            // A new list would be a site of the call; a result taken from an argument is as unknown as it
            Typed list("import \"string\"\nfun f(a, b) { return split(a, b) }\n", "f");
            EXPECT_EQ(list.returns(), "unknown");

            Typed entry("fun f(xs) { return pop(xs) }\n", "f");
            EXPECT_EQ(entry.returns(), "unknown");

            // No shape takes this many
            Typed count("fun f(a) { return sqrt(a, a) }\n", "f");
            EXPECT_EQ(count.returns(), "unknown");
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
            EXPECT_EQ(g->target, CallFact::Target::Unknown);
            EXPECT_EQ(g->reason, "is not a function it can compile");

            const CallFact* nope = callNamed(*t.f, "nope");
            ASSERT_NE(nope, nullptr);
            EXPECT_EQ(nope->target, CallFact::Target::Unknown);
            EXPECT_EQ(nope->reason, "has no signature");

            const CallFact* p = callNamed(*t.f, "p");
            ASSERT_NE(p, nullptr);
            EXPECT_EQ(p->target, CallFact::Target::Value);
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

        // ---------------------------------------------------------------------------------------
        // The pass: a native fun types fully or does not compile
        // ---------------------------------------------------------------------------------------

        namespace
        {
            std::string loggedErrors;

            struct ErrorCollector : public Logger::LogSink
            {
                virtual void processLog(const Logger::Info& info) override
                {
                    if (info.level == Logger::InfoLevel::error)
                        loggedErrors += info.message + "\n";
                }
            };

            // Every error logged compiling and running `source` at a level, and what it gave
            InterpretResult compileAt(const std::string& source, VmOptimizationLevel level, std::string& errors, const std::function<void(VM&)>& setup = {})
            {
                MockLogger<ErrorCollector> logger;
                loggedErrors.clear();

                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                if (setup)
                    setup(vm);

                const InterpretResult result = vm.interpretFromText(source);
                errors = loggedErrors;
                return result;
            }

            void expectRefused(const std::string& source, const std::string& what, const std::function<void(VM&)>& setup = {})
            {
                for (auto level : { VmOptimizationLevel::O0, VmOptimizationLevel::O3 })
                {
                    std::string errors;

                    EXPECT_EQ(compileAt(source, level, errors, setup), InterpretResult::COMPILE_ERROR) << source;
                    EXPECT_NE(errors.find("native fun 'f': " + what), std::string::npos) << source << "\n" << errors;
                }
            }

            void expectCompiles(const std::string& source)
            {
                for (auto level : { VmOptimizationLevel::O0, VmOptimizationLevel::O3 })
                {
                    std::string errors;

                    EXPECT_EQ(compileAt(source, level, errors), InterpretResult::OK) << source << "\n" << errors;
                }
            }
        }

        TEST(TypeInferencePass, AUnionIsRefused)
        {
            expectRefused("native fun f(n: int) { var pi = 0\nfor (var i = 0; i < n; i++) { pi = pi + 0.5 }\nreturn pi }\n", "'pi' is int|float: give it a specifier");
        }

        TEST(TypeInferencePass, AClosureIsRefused)
        {
            expectRefused("native fun f(n: int) { var g = fun() { return 1 }\nreturn n }\n", "a closure or nested fun cannot be compiled");
        }

        TEST(TypeInferencePass, AValueCallIsRefused)
        {
            expectRefused("native fun f(n: int) { var p = n\nreturn p(1) }\n", "a call of a value cannot be compiled");
        }

        TEST(TypeInferencePass, AReassignedCalleeIsRefused)
        {
            expectRefused("fun g(x) { return x }\ng = 5\nnative fun f(n: int) { return g(n) }\n", "'g' is not a function it can compile");
        }

        TEST(TypeInferencePass, AClassInstanceIsRefused)
        {
            expectRefused("class P { init(x) { this.x = x } }\nnative fun f(n: int) { return P(n) }\n",
                          "'P' is a class: a native fun can't make class instances yet");
        }

        TEST(TypeInferencePass, ANativeWithoutSignatureIsRefused)
        {
            expectRefused("native fun f(n: int) { return nosig(n) }\n", "'nosig' has no signature", [](VM& vm) {
                vm.defineNative("nosig", [](VM*, int, Value* args) -> Value { return args[0]; });
            });
        }

        TEST(TypeInferencePass, AWrongWriteIsRefused)
        {
            expectRefused("native fun f(xs: [float]) { xs.push(1) }\n", "'1' is int but the list holds float: convert it first");
        }

        TEST(TypeInferencePass, RecursionIsRefused)
        {
            expectRefused("native fun f(n: int) { if (n < 1) { return 0 }\nreturn f(n - 1) }\n", "'f' calls itself: give it a return type");
        }

        // The C++ of a native reads a table's keys where they stand, never running __get / __set: a
        // program that names one keeps its natives off tables
        TEST(TypeInferencePass, ATableWithMetamethodsIsRefused)
        {
            const std::string reads = "native fun f(t: {int}): int?\n{\n    return t[\"a\"]\n}\n";

            expectRefused("var hook = \"__get\"\n" + reads, "a table cannot be read in a native fun when the program names a metamethod");
            expectRefused("var hook = \"__set\"\nnative fun f(t: {int})\n{\n    t.a = 1\n}\n", "a table cannot be read in a native fun when the program names a metamethod");
            expectCompiles(reads);
        }

        TEST(TypeInferencePass, TypedCodeCompiles)
        {
            // typed_specifiers.pg's mean
            expectCompiles(
                "native fun mean(xs: [float], n: int): float\n{\n    var total: float = 0\n    for (var i = 0; i < n; i++)\n    {\n        total = total + xs[i]\n    }\n    return total / n\n}\n"
                "var data = [1, 2, 3, 4]\nmean(data, 4)\n");

            // compute_pi
            std::string pi = computePiTyped;
            pi.replace(0, 3, "native fun");
            expectCompiles(pi + "computePi(100)\n");

            // matmul
            expectCompiles("native " + multiply);

            // The boids neighbour loop (benchmark/aot_experiment/bench_boids.pg's flockStep)
            expectCompiles(
                "import \"math\"\nimport \"algorithm\"\n"
                "const RADIUS = 40.0\nconst SEPARATION_RADIUS = 16.0\nconst SEPARATION = 2400.0\nconst ALIGNMENT = 1.0\nconst COHESION = 0.8\nconst MIN_SPEED = 60.0\nconst MAX_SPEED = 160.0\n"
                "fun cellKey(cx: int, cy: int): int\n{\n    return cx * 10000 + cy\n}\n"
                "native fun flockStep(xs: [float], ys: [float], vxs: [float], vys: [float], cxs: [int], cys: [int], grid: {[int]}, n: int, dt: float, width: float, height: float, outX: [float], outY: [float], outVx: [float], outVy: [float])\n"
                "{\n"
                "    var radius2 = RADIUS * RADIUS\n"
                "    var separation2 = SEPARATION_RADIUS * SEPARATION_RADIUS\n"
                "    for (var i = 0; i < n; i++)\n"
                "    {\n"
                "        var x = xs[i]\n        var y = ys[i]\n        var vx = vxs[i]\n        var vy = vys[i]\n"
                "        var cx = cxs[i]\n        var cy = cys[i]\n"
                "        var count = 0\n        var meanVx = 0.0\n        var meanVy = 0.0\n        var centreX = 0.0\n        var centreY = 0.0\n        var awayX = 0.0\n        var awayY = 0.0\n"
                "        for (var dx = -1; dx <= 1; dx++)\n"
                "        {\n"
                "            var column = cellKey(cx + dx, cy)\n"
                "            for (var dy = -1; dy <= 1; dy++)\n"
                "            {\n"
                "                var cell = grid[column + dy]\n"
                "                if (cell != none)\n"
                "                {\n"
                "                    for (var j : cell)\n"
                "                    {\n"
                "                        var ox = xs[j] - x\n                        var oy = ys[j] - y\n                        var d2 = ox * ox + oy * oy\n"
                "                        if (d2 < radius2)\n"
                "                        {\n"
                "                            count++\n"
                "                            meanVx = meanVx + vxs[j]\n                            meanVy = meanVy + vys[j]\n"
                "                            centreX = centreX + xs[j]\n                            centreY = centreY + ys[j]\n"
                "                            if (d2 < separation2 and d2 > 0.0001)\n"
                "                            {\n"
                "                                awayX = awayX - ox / d2\n                                awayY = awayY - oy / d2\n"
                "                            }\n"
                "                        }\n"
                "                    }\n"
                "                }\n"
                "            }\n"
                "        }\n"
                "        count = count - 1\n        meanVx = meanVx - vx\n        meanVy = meanVy - vy\n        centreX = centreX - x\n        centreY = centreY - y\n"
                "        if (count > 0)\n"
                "        {\n"
                "            var c = toFloat(count)\n"
                "            var ax = ALIGNMENT * (meanVx / c - vx) + COHESION * (centreX / c - x) + SEPARATION * awayX\n"
                "            var ay = ALIGNMENT * (meanVy / c - vy) + COHESION * (centreY / c - y) + SEPARATION * awayY\n"
                "            vx = vx + ax * dt\n            vy = vy + ay * dt\n"
                "        }\n"
                "        var speed = sqrt(vx * vx + vy * vy)\n"
                "        if (speed > MAX_SPEED)\n        {\n            vx = vx * MAX_SPEED / speed\n            vy = vy * MAX_SPEED / speed\n        }\n"
                "        else if (speed < MIN_SPEED and speed > 0.0001)\n        {\n            vx = vx * MIN_SPEED / speed\n            vy = vy * MIN_SPEED / speed\n        }\n"
                "        x = x + vx * dt\n        y = y + vy * dt\n"
                "        if (x < 0.0) { x = x + width }\n        if (x >= width) { x = x - width }\n        if (y < 0.0) { y = y + height }\n        if (y >= height) { y = y - height }\n"
                "        outX[i] = x\n        outY[i] = y\n        outVx[i] = vx\n        outVy[i] = vy\n"
                "    }\n"
                "}\n");
        }

        TEST(TypeInferencePass, NoNativeFunNoWork)
        {
            MockLogger<MockSink> logger;
            EntitySystem ecs;
            VM vm;
            ecs.setupVm(vm);

            std::string source;

            for (int i = 0; i < 2000; ++i)
                source += "fun f" + std::to_string(i) + "(a) { return a + " + std::to_string(i) + " }\n";

            Lexer lexer;
            lexer.readFromText(source);
            Parser parser(lexer.getTokens());
            auto statements = parser.parse();

            TypeInferencePass pass;
            EXPECT_FALSE(pass.runPass(&vm, statements));
            EXPECT_EQ(pass.types(), nullptr);
            EXPECT_TRUE(pass.takeErrors().empty());
        }

        // ---------------------------------------------------------------------------------------
        // --dump-ssa: the types beside the values
        // ---------------------------------------------------------------------------------------

        TEST(TypeInference, DumpNotesTypes)
        {
            Typed t("fun f(x: float) { var y = x * 2\nreturn y }\n", "f");

            Locations locs;
            const BodyIR ir = buildFunction(*t.f->function, locs, [](const std::string&) { return true; }, NativeFacts(nullptr));

            const auto& expressions = t.f->expressions;
            const std::string noted = ir.dump([&expressions](const void* origin) -> std::string {
                const auto it = expressions.find(static_cast<const Expression*>(origin));
                return it == expressions.end() ? "" : it->second.text();
            });

            EXPECT_NE(noted.find("   : float"), std::string::npos) << noted;

            // With no note, the dump is what it was
            EXPECT_EQ(ir.dump({}), ir.dump());
            EXPECT_EQ(ir.dump().find("   : "), std::string::npos);
        }

        // ---------------------------------------------------------------------------------------
        // The final review's findings (each a run that contradicted a type, or valid code refused)
        // ---------------------------------------------------------------------------------------

        TEST(TypeReview, AGlobalReadIsTold)
        {
            // Written somewhere: unknown at every level
            expectRefused("var G = 5\nfun bump() { G = 6 }\nnative fun f(): int { return G + 1 }\n", "'G' is unknown: give it a specifier");
        }

        TEST(TypeReview, AnInferredConstIsTrustedAtO3)
        {
            // Never written: ProgramConstsPass proves it a const at O3, where it is typed by its value
            // (the user's call, 2026-12-01: an optimization that only O3 has is fine when it is sound)
            const std::string source = "var G = 5\nnative fun f(): int { return G + 1 }\n";
            std::string errors;

            EXPECT_EQ(compileAt(source, VmOptimizationLevel::O3, errors), InterpretResult::OK) << errors;

            EXPECT_EQ(compileAt(source, VmOptimizationLevel::O0, errors), InterpretResult::COMPILE_ERROR);
            EXPECT_NE(errors.find("'G' is unknown: give it a specifier"), std::string::npos) << errors;
        }

        TEST(TypeReview, AListGivenToATypedParameterIsNotKnownAfter)
        {
            Typed t("fun g(xs: [float]) { }\nfun f() { var a = [1]\ng(a)\nreturn a[0] }\n", "f");
            EXPECT_EQ(t.returns(), "unknown");
        }

        TEST(TypeReview, AListAssignedToATypedLocalTakesItsElements)
        {
            Typed t("fun f() { var b = [1]\nvar xs: [float] = [2.0]\nxs = b\nreturn b[0] }\n", "f");
            EXPECT_EQ(t.returns(), "int|float|none");
        }

        TEST(TypeReview, ALoopOverATableGivesItsKeys)
        {
            Typed t("fun f() { var last = 0\nfor (var k : {a: 1, b: 2}) { last = k }\nreturn last }\n", "f");
            EXPECT_EQ(t.returns(), "int|string");
        }

        TEST(TypeReview, ALoopOverAListKeepsItsNones)
        {
            Typed t("fun f() { var last = 0\nfor (var x : [1, none, 2]) { last = x }\nreturn last }\n", "f");
            EXPECT_EQ(t.returns(), "int?");
        }

        TEST(TypeReview, AListGivenToAScriptFunctionEscapes)
        {
            Typed t("fun store(t, xs) { t.k = xs }\nfun f() { var t = {}\nvar a = []\nstore(t, a)\nreturn a[0] }\n", "f");
            EXPECT_EQ(t.returns(), "unknown");
        }

        TEST(TypeReview, SitesStillChangingAtTheLastRoundAreUnknown)
        {
            std::string body = "fun f() { var a0 = [1.5]\n";

            for (int i = 1; i <= 10; ++i)
                body += "var a" + std::to_string(i) + " = []\n";

            body += "for (var i = 0; i < 1; i++) {\n";

            for (int i = 10; i >= 1; --i)
                body += "a" + std::to_string(i) + ".push(a" + std::to_string(i - 1) + "[0])\n";

            body += "}\nreturn a10[0] }\n";

            Typed t(body, "f");
            EXPECT_EQ(t.returns(), "unknown");
        }

        TEST(TypeReview, ANativeFunsReturnIsChecked)
        {
            expectRefused("native fun f(a: bool) { if (a) { return 1 }\nreturn 1.5 }\n", "'f' returns int|float: give it a return type");
        }

        TEST(TypeReview, AssigningASpecifiedLocalEndsItsNarrowing)
        {
            Typed t("fun id(v) { return v }\nfun f(x: float?) { if (x != none) { x = none\nreturn id(x) }\nreturn 0.0 }\n", "f");
            EXPECT_EQ(t.returns(), "float?");
        }

        TEST(TypeReview, PushGivesTheList)
        {
            Typed t("fun f() { var xs = [1]\nvar r = xs.push(2)\nreturn r }\n", "f");
            EXPECT_EQ(t.returns(), "[int]");
        }

        TEST(TypeReview, AConstWrittenSomewhereIsNotKnown)
        {
            Typed assigned("const N = 1\nfun bump() { N = 1.5 }\nfun f() { return N }\n", "f");
            EXPECT_EQ(assigned.returns(), "unknown");

            Typed redeclared("const N = 1\nvar N = 2.5\nfun f() { return N }\n", "f");
            EXPECT_EQ(redeclared.returns(), "unknown");
        }

        TEST(TypeReview, ARenamedNativeHasNoSignature)
        {
            Typed t("fun myLen(x) { return \"long\" }\nvar len = myLen\nfun f() { return len([1]) }\n", "f");
            EXPECT_EQ(t.returns(), "unknown");
        }

        TEST(TypeReview, AHostGlobalIsNotKnown)
        {
            Typed t("fun f() { return HOST }\n", "f", [](VM& vm) { vm.defineNative("unused", [](VM*, int, Value*) -> Value { return makeNoneValue(); }); vm.interpretFromText("var HOST = 5\n"); });
            EXPECT_EQ(t.returns(), "unknown");
        }

        TEST(TypeReview, ShadowedAndReusedNamesCompile)
        {
            expectCompiles("native fun f(n: int): int { var x = 1\n{ var x = \"s\" }\nreturn x }\n");
            expectCompiles("native fun f(n: int): float { var t = 0.0\nfor (var i = 0; i < n; i++) { t = t + 1 }\nfor (var i = 0.5; i < 3.0; i = i + 1.0) { t = t + i }\nreturn t }\n");
        }

        TEST(TypeReview, OnlyTheLastRoundsCalleesAreChecked)
        {
            expectCompiles("fun fill(xs) { xs.push(1) }\nnative fun f(n: int): int { var a = []\nfor (var i = 0; i < n; i++) { fill(a)\na.push(2) }\nreturn len(a) }\n");
        }

        TEST(TypeReview, PrintTakesSeveralAndAWrongCountIsTold)
        {
            expectCompiles("native fun f(a: int, b: float) { print(a, b) }\n");
            expectRefused("native fun f(a: float): float { return sqrt(a, a) }\n", "'sqrt' does not take (float, float)");
        }
    }
}
