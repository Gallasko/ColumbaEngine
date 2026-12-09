#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/aot/aot_runtime.h"
#include "Compiler/aot/registry.h"
#include "Compiler/decoded_fusion.h"
#include "Compiler/aot/typed_sz.h"
#include "ECS/entitysystem.h"
#include "serialization.h"
#include "logger.h"
#include "Helpers/process.h"

#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        namespace
        {
            // The script compiled and run in a VM set up as the engine's, at `level`
            struct Compiled
            {
                InterpretResult result;
                std::vector<std::string> natives;  // vm.typedNatives
                std::vector<NativeOutcome> outcomes;  // vm.nativeOutcomes
                std::string output;
                std::string error;
            };

            Compiled compile(const std::string& source, VmOptimizationLevel level = VmOptimizationLevel::O3)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(level);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                Compiled out;
                out.result = vm.interpretFromText(source);
                out.natives = vm.typedNatives;
                out.outcomes = vm.nativeOutcomes;
                out.output = vm.testOutput;
                return out;
            }

            // A Native object's text, read back by the engine's reader
            UnserializedObject read(const std::string& text)
            {
                return UnserializedObject(text, "", true);
            }

            std::string attr(const UnserializedObject& node, const std::string& key)
            {
                const auto& child = node[key];
                return child.isNull() or child.isClassObject() ? "<missing " + key + ">" : child.getAsAttribute().value;
            }

            // A child object's class, cut where the reader runs past it (see szmodule.cpp's classNameOf)
            std::string classOf(const UnserializedObject& node)
            {
                std::string type = node.getObjectType();
                type = type.substr(0, type.find(" {"));

                while (not type.empty() and type.back() == ' ')
                    type.pop_back();

                return type;
            }

            // The objects of a Vector, in order
            std::vector<const UnserializedObject*> items(const UnserializedObject& vector)
            {
                std::vector<const UnserializedObject*> out;

                for (const auto& child : vector.children)
                    if (not child.isNull())
                        out.push_back(&child);

                return out;
            }

            const char* const SumSquares =
                "import \"string\"\n"
                "\n"
                "native fun sumSquares(xs: [float]): float\n"
                "{\n"
                "    var total = 0.0\n"
                "    for (var x : xs)\n"
                "        total = total + x * x\n"
                "    return total\n"
                "}\n"
                "\n"
                "var data = [1, 2, 3]\n"
                "print(sumSquares(data))\n"
                "print(toString(data[0]))\n";

            // The hash written into a Native's text
            std::string hashIn(const std::string& native)
            {
                return attr(read(native), "hash");
            }

            // The walk of the first ForIn of `f(xs: [float])`'s body, or the compile's error
            std::string walkOfBody(const std::string& body, const std::string& more = "")
            {
                const Compiled c = compile(more + "native fun f(xs: [float])\n{\n" + body + "\n}\nf([1.0, 2.0])\n");

                if (c.result == InterpretResult::COMPILE_ERROR or c.natives.empty())
                    return "<not compiled: result " + std::to_string(static_cast<int>(c.result)) + ", " + std::to_string(c.natives.size()) + " natives>";

                const auto native = read(c.natives.back());
                const auto functions = items(native["functions"]);

                if (functions.empty())
                    return "<no function>";

                std::function<std::string(const UnserializedObject&)> find = [&](const UnserializedObject& node) -> std::string {
                    if (not node.isClassObject())
                        return "";

                    if (classOf(node) == "ForIn")
                        return attr(node, "walk");

                    for (const auto& child : node.children)
                    {
                        const std::string found = child.isNull() ? "" : find(child);

                        if (not found.empty())
                            return found;
                    }

                    return "";
                };

                return find((*functions[0])["body"]);
            }
        }

        TEST(TypedSz, OutcomesNameCompiledAndInterpreted)
        {
            // An import in a native fun's body has no typed AST form: it stays interpreted
            const Compiled c = compile(std::string(SumSquares) +
                                       "native fun g(x: int): int\n{\n    import \"math\"\n    return x + 1\n}\nprint(g(1))\n");
            ASSERT_EQ(c.result, InterpretResult::OK);
            ASSERT_EQ(c.outcomes.size(), 2u);

            EXPECT_EQ(c.outcomes[0].name, "sumSquares");
            EXPECT_EQ(c.outcomes[0].hash, hashIn(c.natives[0]));
            EXPECT_TRUE(c.outcomes[0].reason.empty());

            EXPECT_EQ(c.outcomes[1].name, "g");
            EXPECT_TRUE(c.outcomes[1].hash.empty());
            EXPECT_NE(c.outcomes[1].reason.find("has no typed AST form"), std::string::npos);
            EXPECT_EQ(c.outcomes[1].line, 16);  // the import's line
        }

        TEST(TypedSz, SumSquaresIsWritten)
        {
            const Compiled c = compile(SumSquares);
            ASSERT_EQ(c.result, InterpretResult::OK);
            ASSERT_EQ(c.natives.size(), 1u);

            const auto native = read(c.natives[0]);
            ASSERT_FALSE(native.isNull()) << c.natives[0];
            EXPECT_EQ(c.natives[0].rfind("Native {\n", 0), 0u) << c.natives[0];
            EXPECT_EQ(attr(native, "name"), "sumSquares");
            EXPECT_EQ(attr(native, "entry"), "sumSquares__0");
            EXPECT_EQ(attr(native, "hash").size(), 16u);

            const auto functions = items(native["functions"]);
            ASSERT_EQ(functions.size(), 1u) << c.natives[0];

            const auto& f = *functions[0];
            EXPECT_EQ(attr(f, "id"), "sumSquares__0");
            EXPECT_EQ(attr(f, "returns"), "float");

            const auto params = items(f["params"]);
            ASSERT_EQ(params.size(), 1u);
            EXPECT_EQ(attr(*params[0], "key"), "xs");
            EXPECT_EQ(attr(*params[0], "spec"), "[float]");

            const auto& body = f["body"];
            EXPECT_EQ(classOf(body), "Block");

            const auto statements = items(body["body"]);
            ASSERT_EQ(statements.size(), 3u) << c.natives[0];
            EXPECT_EQ(classOf(*statements[0]), "Var");
            EXPECT_EQ(classOf(*statements[1]), "ForIn");
            EXPECT_EQ(classOf(*statements[2]), "Return");

            EXPECT_EQ(attr(*statements[1], "type"), "float");
            EXPECT_EQ(attr(*statements[1], "walk"), "stable");
            EXPECT_EQ(attr(*statements[1], "line"), "6");
        }

        TEST(TypedSz, ForInWalks)
        {
            EXPECT_EQ(walkOfBody("var out = []\nfor (var x : xs)\n    out.push(x)"), "stable");
            EXPECT_EQ(walkOfBody("for (var x : xs)\n    xs[0] = x"), "resized");
            EXPECT_EQ(walkOfBody("var ys = xs\nfor (var x : xs)\n    ys.push(x)"), "resized");
            EXPECT_EQ(walkOfBody("for (var x : xs)\n    drop(xs)", "fun drop(l)\n{\n    l.pop()\n}\n"), "resized");
            EXPECT_EQ(walkOfBody("for (var x : xs)\n    print(x)"), "stable");

            // A fresh local read as a value (aliased) may be the walked list: final review, Critical 1
            EXPECT_EQ(walkOfBody("var ys = [1.0]\nvar zs = ys\nfor (var x : zs)\n    ys.push(x)"), "resized");
        }

        TEST(TypedSz, FloatLiteralsAreBits)
        {
            const Compiled c = compile("native fun f(): float\n{\n    return 0.1\n}\nf()\n");
            ASSERT_EQ(c.natives.size(), 1u);
            EXPECT_NE(c.natives[0].find("bits: __PGSA string {3fb999999999999a}"), std::string::npos) << c.natives[0];
        }

        TEST(TypedSz, StringLiteralsAreCxx)
        {
            const Compiled c = compile("native fun s(): string\n{\n    return \"a\\\"b\\n\"\n}\ns()\n");
            ASSERT_EQ(c.natives.size(), 1u);
            EXPECT_NE(c.natives[0].find("c: __PGSA string {a\\\"b\\n}"), std::string::npos) << c.natives[0];
        }

        TEST(TypedSz, HashIsStableAndSensitive)
        {
            const std::string source = "native fun f(): float\n{\n    var a = 0.1\n    return a * 2.0\n}\nf()\n";

            const Compiled first = compile(source);
            const Compiled again = compile(source);
            ASSERT_EQ(first.natives.size(), 1u);
            ASSERT_EQ(again.natives.size(), 1u);
            EXPECT_EQ(hashIn(first.natives[0]), hashIn(again.natives[0]));

            std::string changed = source;
            changed.replace(changed.find("0.1"), 3, "0.2");
            const Compiled literal = compile(changed);
            ASSERT_EQ(literal.natives.size(), 1u);
            EXPECT_NE(hashIn(first.natives[0]), hashIn(literal.natives[0]));

            const Compiled moved = compile("\n" + source);
            ASSERT_EQ(moved.natives.size(), 1u);
            EXPECT_NE(hashIn(first.natives[0]), hashIn(moved.natives[0]));

            const Compiled o0 = compile(source, VmOptimizationLevel::O0);
            ASSERT_EQ(o0.natives.size(), 1u);
            EXPECT_EQ(hashIn(first.natives[0]), hashIn(o0.natives[0]));

            // The hash is the one of the text without it
            std::string text = first.natives[0];
            const std::string line = "\thash: __PGSA string {" + hashIn(text) + "},\n";
            const auto at = text.find(line);
            ASSERT_NE(at, std::string::npos) << text;
            text.erase(at, line.size());
            EXPECT_EQ(aot::hashOf(text), hashIn(first.natives[0]));
        }

        // A list method written either way (O0 keeps xs.push, O2+ rewrites it __push(xs)) is one typed AST
        TEST(TypedSz, ListCallsAreOneForm)
        {
            const std::string source = "native fun f(xs: [float]): int\n{\n    xs.push(1.0)\n    return len(xs)\n}\nf([2.0])\n";

            const Compiled o0 = compile(source, VmOptimizationLevel::O0);
            const Compiled o3 = compile(source, VmOptimizationLevel::O3);
            ASSERT_EQ(o0.natives.size(), 1u);
            ASSERT_EQ(o3.natives.size(), 1u);
            EXPECT_EQ(o0.natives[0], o3.natives[0]);
            EXPECT_NE(o3.natives[0].find("to: __PGSA string {list}"), std::string::npos) << o3.natives[0];
        }

        // A native's call names it in full and says whether it may run in any order: one that writes its
        // list, writes outside the program (print) or may raise (substring, charAt) may not
        TEST(TypedSz, CallsNameTheirNativeAndWhetherItIsPure)
        {
            const Compiled c = compile("import \"string\"\nnative fun f(xs: [float], s: string): float\n{\n    xs.push(1.0)\n"
                                       "    print(len(xs))\n    print(substring(s, 1) + charAt(s, 0))\n"
                                       "    return sqrt(toFloat(len(xs)))\n}\nf([2.0], \"abc\")\n");
            ASSERT_EQ(c.natives.size(), 1u);

            const std::string& text = c.natives[0];

            auto called = [&text](const std::string& name) {
                const size_t at = text.find("name: __PGSA string {" + name + "},");
                return at == std::string::npos ? std::string() : text.substr(at, text.find("args:", at) - at);
            };

            EXPECT_NE(called("push").find("native: __PGSA string {__push},"), std::string::npos) << text;
            EXPECT_NE(called("push").find("pure: __PGSA bool {false}"), std::string::npos) << text;
            EXPECT_NE(called("len").find("pure: __PGSA bool {true}"), std::string::npos) << text;
            EXPECT_NE(called("print").find("pure: __PGSA bool {false}"), std::string::npos) << text;
            EXPECT_NE(called("sqrt").find("native: __PGSA string {sqrt},"), std::string::npos) << text;
            EXPECT_NE(called("sqrt").find("pure: __PGSA bool {true}"), std::string::npos) << text;
            EXPECT_NE(called("substring").find("pure: __PGSA bool {false}"), std::string::npos) << text;
            EXPECT_NE(called("charAt").find("pure: __PGSA bool {false}"), std::string::npos) << text;
        }

        TEST(TypedSz, ReachedFunctionsAreIncluded)
        {
            const Compiled c = compile("fun key(a: int, b: int): int\n{\n    return a * 10000 + b\n}\n"
                                       "native fun f(n: int): int\n{\n    return key(n, n)\n}\nf(2)\n");
            ASSERT_EQ(c.result, InterpretResult::OK);
            ASSERT_EQ(c.natives.size(), 1u);

            const auto native = read(c.natives[0]);
            const auto functions = items(native["functions"]);
            ASSERT_EQ(functions.size(), 2u) << c.natives[0];
            EXPECT_EQ(attr(*functions[0], "name"), "f");
            EXPECT_EQ(attr(*functions[1], "name"), "key");

            const std::string keyId = attr(*functions[1], "id");
            EXPECT_NE(c.natives[0].find("fn: __PGSA string {" + keyId + "}"), std::string::npos) << c.natives[0];
        }

        // A native fun that does not compile writes nothing
        TEST(TypedSz, RefusedNativesAreNotWritten)
        {
            const Compiled c = compile("native fun f(a: int)\n{\n    var g = fun() { return 1 }\n}\n");
            EXPECT_EQ(c.result, InterpretResult::COMPILE_ERROR);
            EXPECT_TRUE(c.natives.empty());
        }

        TEST(TypedSz, FileReadsBack)
        {
            const Compiled c = compile(SumSquares);
            ASSERT_EQ(c.natives.size(), 1u);

            const std::string file = aot::typedNativesFile({c.natives[0], c.natives[0]});
            const auto newline = file.find('\n');
            ASSERT_EQ(file.substr(0, newline), "1.0.0");

            auto objects = Serializer::readData("1.0.0", file.substr(newline + 1));
            ASSERT_EQ(objects.count("typednatives"), 1u) << file;

            UnserializedObject top(objects["typednatives"], "typednatives");
            ASSERT_FALSE(top.isNull()) << file;
            EXPECT_EQ(attr(top, "version"), std::to_string(aot::AotVersion));

            // The same native twice is written once
            const auto natives = items(top["natives"]);
            ASSERT_EQ(natives.size(), 1u) << file;
            EXPECT_EQ(attr(*natives[0], "name"), "sumSquares");
        }

        TEST(TypedSz, CliWritesTheFile)
        {
            const auto dir = std::filesystem::temp_directory_path() / ("pg_typed_sz_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
            std::filesystem::create_directories(dir);

            const auto script = dir / "game.pg";
            {
                std::ofstream out(script);
                out << SumSquares;
            }

            const auto natives = dir / "n.sz";
            const auto run = process::run({(std::filesystem::current_path() / "PgCompilerBootstrap").string(), "--typed-natives", natives.string(), script.string()}, {});
            EXPECT_EQ(run.code, 0) << run.out << run.err;
            ASSERT_TRUE(std::filesystem::exists(natives)) << run.out << run.err;

            // The file reads with the sz module, as the generator will read it
            const Compiled back = compile("import \"sz\" as sz\nimport \"file\"\nvar f = sz.parse(readFile(\"" + natives.generic_string() + "\"))\n"
                                          "__dprint(f.typednatives.version)\n__dprint(f.typednatives.natives[0].name)\n");
            EXPECT_EQ(back.result, InterpretResult::OK);
            EXPECT_EQ(back.output, std::to_string(aot::AotVersion) + "\nsumSquares\n");

            std::filesystem::remove_all(dir);
        }

        // ---- The swap: a native fun's define puts its registered C++ in the closure's place

        namespace
        {
            const char* const PlusOne = "import \"string\"\nnative fun f(n: int): int\n{\n    return n + 1\n}\n__dprint(toString(f(1)))\n";

            std::string hashOfScript(const std::string& source)
            {
                const Compiled c = compile(source);
                return c.natives.empty() ? "" : hashIn(c.natives[0]);
            }

            // A native registered for the test only
            struct Registered
            {
                std::string name, hash;

                Registered(const std::string& name, const std::string& hash, NativeFn fn) : name(name), hash(hash)
                {
                    aot::AotRegistry::instance().add(name, hash, fn);
                }

                ~Registered() { aot::AotRegistry::instance().remove(name, hash); }
            };

            Value hundred(VM*, int, Value*) { return makeIntValue(100); }

            struct TempDir
            {
                std::filesystem::path dir = std::filesystem::temp_directory_path() / ("pg_aot_swap_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());

                TempDir() { std::filesystem::create_directories(dir); }
                ~TempDir() { std::filesystem::remove_all(dir); }

                std::string write(const std::string& name, const std::string& text) const
                {
                    std::ofstream out(dir / name);
                    out << text;
                    return (dir / name).string();
                }
            };

            // The script compiled to a .pgc by one VM, then run from it by another
            std::string runThroughPgc(const std::string& source, const TempDir& tmp, const std::function<void()>& beforeRun = {})
            {
                const std::string script = tmp.write("s.pg", source);
                const std::string pgc = (tmp.dir / "s.pgc").string();

                {
                    EntitySystem ecs;
                    ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                    VM vm;
                    ecs.setupVm(vm);
                    EXPECT_EQ(vm.interpretFromFile(script, true, pgc), InterpretResult::OK);
                }

                if (beforeRun)
                    beforeRun();

                EntitySystem ecs;
                VM vm;
                ecs.setupVm(vm);
                EXPECT_EQ(vm.interpretFromBytecodeFile(pgc), InterpretResult::OK);
                return vm.testOutput;
            }
        }

        TEST(AotSwap, RegisteredRuns)
        {
            const std::string hash = hashOfScript(PlusOne);
            ASSERT_EQ(hash.size(), 16u);

            Registered native("f", hash, hundred);

            EXPECT_EQ(compile(PlusOne, VmOptimizationLevel::O0).output, "100\n");
            EXPECT_EQ(compile(PlusOne, VmOptimizationLevel::O3).output, "100\n");

            TempDir tmp;
            EXPECT_EQ(runThroughPgc(PlusOne, tmp), "100\n");
        }

        // A web page's ?info: what became of each native, printed whatever the build's logs (they compile to
        // nothing in a web Release build)
        TEST(AotSwap, ReportPrintsEachNativeOnStdout)
        {
            const std::string plusTwo = std::string(PlusOne).replace(std::string(PlusOne).find("n + 1"), 5, "n + 2");

            Registered native("f", hashOfScript(PlusOne), hundred);

            aot::AotRegistry::instance().setReport(true);

            testing::internal::CaptureStdout();
            compile(PlusOne);
            compile(plusTwo);
            const std::string printed = testing::internal::GetCapturedStdout();

            aot::AotRegistry::instance().setReport(false);

            EXPECT_NE(printed.find("native fun 'f': C++\n"), std::string::npos) << printed;
            EXPECT_NE(printed.find("native fun 'f': its C++ was built from another version of the script"), std::string::npos) << printed;

            // Off: nothing printed
            testing::internal::CaptureStdout();
            compile(PlusOne);
            EXPECT_EQ(testing::internal::GetCapturedStdout().find("native fun"), std::string::npos);
        }

        // Review Focus 2: a script edited after its natives were built runs interpreted
        TEST(AotSwap, StaleRunsInterpreted)
        {
            std::string edited = PlusOne;
            edited.replace(edited.find("n + 1"), 5, "n + 2");

            Registered native("f", hashOfScript(edited), hundred);

            EXPECT_EQ(compile(PlusOne).output, "2\n");
        }

        TEST(AotSwap, DisabledRunsInterpreted)
        {
            Registered native("f", hashOfScript(PlusOne), hundred);

            aot::AotRegistry::instance().setEnabled(false);
            const std::string output = compile(PlusOne).output;
            aot::AotRegistry::instance().setEnabled(true);

            EXPECT_EQ(output, "2\n");
        }

        TEST(AotSwap, PgcBuiltBeforeTheNativeSwaps)
        {
            const std::string hash = hashOfScript(PlusOne);
            std::unique_ptr<Registered> native;

            TempDir tmp;
            const std::string output = runThroughPgc(PlusOne, tmp, [&]() { native = std::make_unique<Registered>("f", hash, hundred); });

            EXPECT_EQ(output, "100\n");
        }

        // Final review, Important 6: C++ built from another version of the script (an import edited
        // since the build, say) is said loudly, not only at info level
        TEST(AotSwap, StaleCxxWarns)
        {
            struct Warnings : public Logger::LogSink
            {
                std::mutex lock;
                std::vector<std::string> seen;

                void processLog(const Logger::Info& log) override
                {
                    std::lock_guard<std::mutex> guard(lock);

                    if (log.level == Logger::InfoLevel::warning)
                        seen.push_back(log.message);
                }
            };

            std::string edited = PlusOne;
            edited.replace(edited.find("n + 1"), 5, "n + 2");

            Registered native("f", hashOfScript(edited), hundred);

            auto sink = Logger::registerSink<Warnings>();
            const std::string output = compile(PlusOne).output;
            std::vector<std::string> seen = static_cast<Warnings*>(sink.get())->seen;
            Logger::removeSink(sink);

            EXPECT_EQ(output, "2\n");

            bool warned = false;

            for (const auto& message : seen)
                warned = warned or message.find("native fun 'f': its C++ was built from another version of the script") != std::string::npos;

            EXPECT_TRUE(warned);
        }

        TEST(AotSwap, UnregisteredRunsInterpreted)
        {
            EXPECT_EQ(compile(PlusOne).output, "2\n");
        }

        // ---- aot_runtime.h: each helper against the VM's own operation

        namespace
        {
            const std::vector<int64_t> Ints = {0, 1, -1, 7, (int64_t{1} << 46) - 1, -(int64_t{1} << 46)};
            const std::vector<double> Floats = {0.0, 1e-7, -2.5, 3.0, 1e300};

            // The VM's value, or "throws: <what>"
            template <typename F>
            std::string vmSays(F f)
            {
                try
                {
                    const Value v = f();

                    if (IS_INT(v))
                        return "int " + std::to_string(AS_INT(v));

                    if (IS_DOUBLE(v))
                    {
                        const double d = AS_DOUBLE(v);
                        uint64_t bits;
                        std::memcpy(&bits, &d, sizeof(bits));
                        return "float " + std::to_string(bits);
                    }

                    if (IS_BOOL(v))
                        return AS_BOOL(v) ? "true" : "false";

                    return "other";
                }
                catch (const std::exception& e)
                {
                    return std::string("throws: ") + e.what();
                }
            }

            template <typename F>
            std::string helperSays(F f)
            {
                try
                {
                    return f();
                }
                catch (const std::exception& e)
                {
                    return std::string("throws: ") + e.what();
                }
            }

            std::string intText(int64_t i) { return "int " + std::to_string(i); }

            std::string floatText(double d)
            {
                uint64_t bits;
                std::memcpy(&bits, &d, sizeof(bits));
                return "float " + std::to_string(bits);
            }
        }

        TEST(AotRuntime, IntsMatchTheKernels)
        {
            VM vm;

            for (int64_t a : Ints)
            {
                for (int64_t b : Ints)
                {
                    const std::string at = std::to_string(a) + ", " + std::to_string(b);

                    EXPECT_EQ(helperSays([&] { return intText(aot::addI(a, b)); }), vmSays([&] { return fusion::FAdd::apply(&vm, INT_VAL(a), INT_VAL(b)); })) << at;
                    EXPECT_EQ(helperSays([&] { return intText(aot::subI(a, b)); }), vmSays([&] { return fusion::FSubtract::apply(&vm, INT_VAL(a), INT_VAL(b)); })) << at;
                    EXPECT_EQ(helperSays([&] { return intText(aot::mulI(a, b)); }), vmSays([&] { return fusion::FMultiply::apply(&vm, INT_VAL(a), INT_VAL(b)); })) << at;
                    EXPECT_EQ(helperSays([&] { return intText(aot::divI(&vm, a, b)); }), vmSays([&] { return fusion::FDivide::apply(&vm, INT_VAL(a), INT_VAL(b)); })) << at;
                    EXPECT_EQ(helperSays([&] { return intText(aot::modI(&vm, a, b)); }), vmSays([&] { return fusion::FModulo::apply(&vm, INT_VAL(a), INT_VAL(b)); })) << at;
                }

                EXPECT_EQ(helperSays([&] { return intText(aot::negI(a)); }), vmSays([&] { return vm.negateValue(INT_VAL(a)); })) << a;
            }
        }

        TEST(AotRuntime, FloatsMatchTheKernels)
        {
            VM vm;

            for (double a : Floats)
            {
                for (double b : Floats)
                {
                    const std::string at = std::to_string(a) + ", " + std::to_string(b);

                    EXPECT_EQ(helperSays([&] { return floatText(aot::divF(&vm, a, b)); }), vmSays([&] { return fusion::FDivide::apply(&vm, FLOAT_VAL(a), FLOAT_VAL(b)); })) << at;
                    EXPECT_EQ(helperSays([&] { return floatText(aot::modF(&vm, a, b)); }), vmSays([&] { return fusion::FModulo::apply(&vm, FLOAT_VAL(a), FLOAT_VAL(b)); })) << at;
                    EXPECT_EQ(aot::eqF(a, b), fusion::FEqual::applyCond(&vm, FLOAT_VAL(a), FLOAT_VAL(b))) << at;
                    EXPECT_EQ(aot::neF(a, b), isValueTrue(vm.notEqualsValues(FLOAT_VAL(a), FLOAT_VAL(b)))) << at;
                }
            }

            // Almost zero: the slow path, the VM's own result
            EXPECT_EQ(floatText(aot::divF(&vm, 1.0, 1e-7)), vmSays([&] { return vm.divideValues(FLOAT_VAL(1.0), FLOAT_VAL(1e-7)); }));
        }

        TEST(AotRuntime, NoneRaisesTheVmsError)
        {
            VM vm;

            const std::string vmText = vmSays([&] { return vm.addValues(makeNoneValue(), INT_VAL(0)); });
            ASSERT_EQ(vmText.rfind("throws: ", 0), 0u) << vmText;

            EXPECT_EQ(helperSays([&] { return floatText(aot::floatOf(&vm, makeNoneValue(), aot::Op::Add)); }), vmText);
            EXPECT_EQ(helperSays([&] { return intText(aot::intOf(&vm, makeNoneValue(), aot::Op::Less)); }), vmSays([&] { return vm.lessValues(makeNoneValue(), INT_VAL(0)); }));

            EXPECT_EQ(aot::floatOf(&vm, INT_VAL(3), aot::Op::Add), 3.0);
            EXPECT_EQ(aot::floatOf(&vm, FLOAT_VAL(2.5), aot::Op::Add), 2.5);
        }

        TEST(AotRuntime, ElemFollowsTheVm)
        {
            VM vm;
            Value list = vm.createVector();

            for (int64_t i = 1; i <= 3; ++i)
                aot::push(&vm, list, INT_VAL(i));

            EXPECT_EQ(AS_INT(aot::elem(&vm, list, -1)), 3);
            EXPECT_TRUE(IS_NONE(aot::elem(&vm, list, 3)));
            EXPECT_TRUE(IS_NONE(aot::elem(&vm, list, -4)));
            EXPECT_EQ(aot::length(&vm, list), 3);

            EXPECT_EQ(AS_INT(aot::walkAt(&vm, list, 2)), 3);
            EXPECT_EQ(helperSays([&] { return intText(AS_INT(aot::walkAt(&vm, list, 3))); }), "throws: Vector index out of bounds");

            // A write at the end appends, past it is the VM's error
            aot::setElem(&vm, list, 3, INT_VAL(4));
            EXPECT_EQ(aot::length(&vm, list), 4);
            aot::setElem(&vm, list, -1, INT_VAL(9));
            EXPECT_EQ(AS_INT(aot::elem(&vm, list, 3)), 9);
            EXPECT_EQ(helperSays([&] { aot::setElem(&vm, list, 9, INT_VAL(1)); return std::string("wrote"); }), "throws: Vector index out of bounds");

            vm.releaseAndDelete(list);
        }

        TEST(AotRuntime, ListViewSeesTheElements)
        {
            VM vm;
            Value list = vm.createVector();
            aot::push(&vm, list, FLOAT_VAL(1.5));
            aot::push(&vm, list, FLOAT_VAL(2.5));

            const aot::ListView view(&vm, list);
            EXPECT_EQ(view.size, 2);
            EXPECT_EQ(AS_DOUBLE(view.data[1]), 2.5);

            vm.releaseAndDelete(list);
        }

        TEST(AotRuntime, ConvertArgInPlace)
        {
            VM vm;
            const TypeSpec& floats = *internType("[float]");

            Value list = vm.createVector();
            aot::push(&vm, list, INT_VAL(1));
            aot::push(&vm, list, INT_VAL(2));

            aot::convertArg(&vm, list, floats);
            EXPECT_EQ(AS_DOUBLE(aot::elem(&vm, list, 0)), 1.0);
            EXPECT_EQ(AS_DOUBLE(aot::elem(&vm, list, 1)), 2.0);

            Value mixed = vm.createVector();
            aot::push(&vm, mixed, INT_VAL(1));
            aot::push(&vm, mixed, vm.createString("a"));

            std::string vmError;
            Value copy = mixed;
            vm.convertValue(copy, floats, vmError);
            ASSERT_FALSE(vmError.empty());

            Value fresh = vm.createVector();
            aot::push(&vm, fresh, INT_VAL(1));
            aot::push(&vm, fresh, vm.createString("a"));
            EXPECT_EQ(helperSays([&] { aot::convertArg(&vm, fresh, floats); return std::string("converted"); }), "throws: " + vmError);

            vm.releaseAndDelete(list);
            vm.releaseAndDelete(mixed);
            vm.releaseAndDelete(fresh);
        }

        TEST(AotRuntime, RefCounts)
        {
            VM vm;
            Value list = vm.createVector();
            const uint32_t before = vm.pools.countOf(list);

            {
                aot::Ref first(&vm, list);
                EXPECT_EQ(vm.pools.countOf(list), before + 1);

                {
                    aot::Ref second = first;
                    EXPECT_EQ(vm.pools.countOf(list), before + 2);
                }

                EXPECT_EQ(vm.pools.countOf(list), before + 1);
            }

            EXPECT_EQ(vm.pools.countOf(list), before);
            vm.releaseAndDelete(list);
        }

        TEST(AotRuntime, FloatToIntChecked)
        {
            EXPECT_EQ(aot::toIntChecked(2.9), 2);
            EXPECT_EQ(aot::toIntChecked(-2.9), -2);
            EXPECT_EQ(helperSays([&] { return intText(aot::toIntChecked(1e300)); }), "throws: cannot convert float to int: past the int range");
        }
    }
}
