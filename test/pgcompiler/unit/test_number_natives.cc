#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Helpers/randommodule.h"
#include "Maths/randomnumbergenerator.h"

#include "../../tempfile.h"

#include <cmath>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        // formatNumber (string), log10 (math), sort (algorithm): what the writing tool's charts need
        class NumberNatives : public ::testing::Test
        {
        protected:
            std::string output;

            InterpretResult run(const std::string& body)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                const InterpretResult result = vm.interpretFromText("import \"string\"\nimport \"math\"\nimport \"algorithm\"\n" + body);
                output = vm.testOutput;
                return result;
            }
        };

        TEST_F(NumberNatives, FormatNumberTrimsZeros)
        {
            ASSERT_EQ(run("__dprint(formatNumber(2.5, 2))\n__dprint(formatNumber(117.0, 2))\n__dprint(formatNumber(0.333333, 2))\n"
                          "__dprint(formatNumber(1594, 0))\n__dprint(formatNumber(-0.001, 2))\n__dprint(formatNumber(1.04, 1))\n"
                          "__dprint(formatNumber(-12.5, 1))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "2.5\n117\n0.33\n1594\n0\n1\n-12.5\n");
        }

        TEST_F(NumberNatives, Log10)
        {
            ASSERT_EQ(run("__dprint(formatNumber(log10(1000), 3))\n__dprint(formatNumber(log10(0.01), 3))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "3\n-2\n");
        }

        TEST_F(NumberNatives, SortNumbersAndStrings)
        {
            ASSERT_EQ(run("var a = [3, 1.5, 2]\nsort(a)\n__dprint(join(a, \",\"))\nvar b = sort([\"b\", \"a\", \"c\"])\n__dprint(join(b, \",\"))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.500000,2,3\na,b,c\n");
        }

        // The lexer read "1.json" in a string as the start of a number and refused it
        TEST_F(NumberNatives, AStringMayStartWithADigitThenAPoint)
        {
            ASSERT_EQ(run("var s = \"1.json\"\n__dprint(s)\n__dprint(\"2.5 ms\")\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.json\n2.5 ms\n");
        }

        TEST_F(NumberNatives, SortRefusesMixedLists)
        {
            EXPECT_NE(run("sort([1, \"a\"])\n"), InterpretResult::OK);
        }

        // sort(list, before): before(a, b) true when a goes first; equal ones keep their order
        TEST_F(NumberNatives, SortByAFunction)
        {
            ASSERT_EQ(run("var a = [3, 1, 4, 1, 5, 9, 2, 6]\nsort(a, fun(x, y) { return x > y })\n__dprint(join(a, \",\"))\n"
                          "var w = [\"ccc\", \"a\", \"bb\", \"d\", \"ee\"]\n"
                          "var b = sort(w, fun(x, y) { return strlen(x) < strlen(y) })\n__dprint(join(b, \",\"))\n"
                          "var pts = [{x: 2}, {x: 1}, {x: 3}]\nsort(pts, fun(p, q) { return p.x < q.x })\n"
                          "__dprint(toString(pts[0].x) + toString(pts[1].x) + toString(pts[2].x))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "9,6,5,4,3,2,1,1\na,d,bb,ee,ccc\n123\n");
        }

        // sort(table[, before]): a new list of the keys, the table not changed; the function may read
        // the locals around it
        TEST_F(NumberNatives, SortATablesKeys)
        {
            ASSERT_EQ(run("fun f() {\n"
                          "    var counts = {}\n    counts[\"b\"] = 5\n    counts[\"a\"] = 2\n    counts[\"c\"] = 1\n"
                          "    var keys = sort(counts, fun(a, b) { return counts[a] > counts[b] })\n"
                          "    __dprint(join(keys, \",\"))\n    __dprint(len(counts))\n"
                          "    __dprint(join(sort(counts), \",\"))\n"
                          "}\nf()\n"
                          "var t = {}\nt[\"z\"] = 1\nt[3] = 1\nt[1] = 1\n"
                          "var k = sort(t)\n__dprint(toString(k[0]) + toString(k[1]) + k[2])\n"), InterpretResult::OK);
            EXPECT_EQ(output, "b,a,c\n3\na,b,c\n13z\n");
        }

        // The function may sort too, and may answer anything without the sort going wrong
        TEST_F(NumberNatives, SortByAFunctionThatSortsOrLies)
        {
            ASSERT_EQ(run("var n = 0\n"
                          "var a = [5, 3, 8, 1, 9, 2, 7]\n"
                          "sort(a, fun(x, y) { n += 1\n var inner = sort([y, x])\n return inner[0] == x and x != y })\n"
                          "__dprint(join(a, \",\"))\n__dprint(n > 0)\n"
                          "var b = [5, 3, 8, 1, 9, 2, 7]\n"
                          "sort(b, fun(x, y) { return true })\n__dprint(len(b))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1,2,3,5,7,8,9\ntrue\n7\n");
        }

        TEST_F(NumberNatives, SortStopsOnTheFunctionsError)
        {
            EXPECT_NE(run("sort([2, 1], fun(x, y) { return x.nope < y })\n"), InterpretResult::OK);
            EXPECT_NE(run("sort([2, 1], fun(x) { return true })\n"), InterpretResult::OK);
            EXPECT_NE(run("sort([2, 1], 3)\n"), InterpretResult::OK);
            EXPECT_NE(run("var a = [2, 1]\nsort(a, fun(x, y) { push(a, 0)\n return x < y })\n"), InterpretResult::OK);
        }

        // ------------------------------------------------------------------------------------------
        // The random module's generator (Maths/randomnumbergenerator.h): SplitMix64, the same draws for
        // a seed on every platform, a fresh seed when none is given
        // ------------------------------------------------------------------------------------------

        // The published SplitMix64 vector for seed 0: the generator is the algorithm, not a library's
        TEST(RandomGenerator, SeedZeroGivesTheReferenceValues)
        {
            RandomNumberGenerator rng(0);

            EXPECT_EQ(rng.next(), 0xE220A8397B1DCDAFull);
            EXPECT_EQ(rng.next(), 0x6E789E6AA1B965F4ull);
            EXPECT_EQ(rng.next(), 0x06C45D188009454Full);
        }

        // Pinned draws of each kind: desktop, wasm and Android must all give these
        TEST(RandomGenerator, AFixedSeedGivesFixedDraws)
        {
            RandomNumberGenerator bits(42);
            EXPECT_EQ(bits.next(), 0xBDD732262FEB6E95ull);
            EXPECT_EQ(bits.next(), 0x28EFE333B266F103ull);
            EXPECT_EQ(bits.next(), 0x47526757130F9F52ull);

            // The top 53 bits over 2^53, exact
            RandomNumberGenerator unit(42);
            EXPECT_DOUBLE_EQ(unit.nextDouble(), static_cast<double>(0xBDD732262FEB6E95ull >> 11) / 9007199254740992.0);
            EXPECT_DOUBLE_EQ(unit.nextDouble(), static_cast<double>(0x28EFE333B266F103ull >> 11) / 9007199254740992.0);

            RandomNumberGenerator dice(2026);
            std::vector<int64_t> rolls;
            for (int i = 0; i < 5; ++i)
                rolls.push_back(dice.nextInt(1, 100));
            EXPECT_EQ(rolls, (std::vector<int64_t>{52, 2, 35, 87, 42}));

            // A negative seed is its two's complement
            RandomNumberGenerator negative(static_cast<uint64_t>(int64_t{-5}));
            std::vector<int64_t> signedRolls;
            for (int i = 0; i < 3; ++i)
                signedRolls.push_back(negative.nextInt(-10, 10));
            EXPECT_EQ(signedRolls, (std::vector<int64_t>{9, -2, -4}));
        }

        TEST(RandomGenerator, SameSeedSameSequence)
        {
            RandomNumberGenerator a(123456789);
            RandomNumberGenerator b(123456789);

            std::vector<uint64_t> first;
            for (int i = 0; i < 100; ++i)
            {
                first.push_back(a.next());
                EXPECT_EQ(first.back(), b.next()) << i;
            }

            // setSeed starts the sequence over
            a.setSeed(123456789);
            for (int i = 0; i < 100; ++i)
                EXPECT_EQ(a.next(), first[i]) << i;

            EXPECT_EQ(a.getSeed(), 123456789u);

            // Another seed, other draws
            RandomNumberGenerator c(123456790);
            EXPECT_NE(c.next(), first[0]);
        }

        // Two generators made without a seed, or read from a save that has none, draw apart: the bug was
        // the same sequence on every run of a program
        TEST(RandomGenerator, NoSeedNoSaveDrawsApart)
        {
            RandomNumberGenerator a;
            RandomNumberGenerator b;

            EXPECT_NE(a.getSeed(), b.getSeed());
            EXPECT_NE(a.next(), b.next());

            const auto c = deserialize<RandomNumberGenerator>(UnserializedObject());
            const auto d = deserialize<RandomNumberGenerator>(UnserializedObject());

            EXPECT_NE(c.getState(), d.getState());
            EXPECT_NE(c.getState(), 0u);
        }

        // A save holds where the sequence is: read back, it draws on from there
        TEST(RandomGenerator, ASaveGoesOnWhereItStopped)
        {
            TempFile temp("tmpRandomSave", ".sz");

            RandomNumberGenerator rng(0xFEEDFACECAFEBEEFull);
            rng.next();
            rng.next();

            RandomNumberGenerator copy = rng;

            Serializer serializer;
            serializer.setFile(temp.path);
            serializer.serializeObject("Random Number Generator", rng);

            // Read back from the file, as the shared generator reads global.sz: the map serializeObject fills holds
            // the class without its name, which the reader of a class needs
            serializer.setFile(temp.path);

            auto back = serializer.deserializeObject<RandomNumberGenerator>("Random Number Generator");

            EXPECT_EQ(back.getState(), copy.getState());

            for (int i = 0; i < 10; ++i)
                EXPECT_EQ(back.next(), copy.next()) << i;
        }

        TEST(RandomGenerator, RangesHold)
        {
            RandomNumberGenerator rng(7);

            std::map<int64_t, int> counts;

            for (int i = 0; i < 60000; ++i)
            {
                const double u = rng.nextDouble();
                EXPECT_GE(u, 0.0);
                EXPECT_LT(u, 1.0);

                const double r = rng.nextRange(2.5, 3.0);
                EXPECT_GE(r, 2.5);
                EXPECT_LT(r, 3.0);

                // min above max: min included, max excluded all the same
                const double back = rng.nextRange(1.0, -1.0);
                EXPECT_LE(back, 1.0);
                EXPECT_GT(back, -1.0);

                const int64_t roll = rng.nextInt(1, 6);
                ASSERT_GE(roll, 1);
                ASSERT_LE(roll, 6);
                counts[roll]++;

                const int64_t wide = rng.nextInt(INT64_MIN, INT64_MAX);
                (void)wide;

                const int n = rng.generateNumber();
                EXPECT_GE(n, 0);
            }

            // Every face, each about a sixth (10000 expected, a standard deviation of about 91)
            ASSERT_EQ(counts.size(), 6u);
            for (const auto& [face, count] : counts)
            {
                EXPECT_GT(count, 9000) << face;
                EXPECT_LT(count, 11000) << face;
            }

            EXPECT_EQ(rng.nextInt(7, 7), 7);
            EXPECT_DOUBLE_EQ(rng.nextRange(5.0, 5.0), 5.0);

            // A span past the largest double stays finite
            for (int i = 0; i < 1000; ++i)
            {
                const double huge = rng.nextRange(-1e308, 1e308);
                EXPECT_TRUE(std::isfinite(huge));
                EXPECT_GE(huge, -1e308);
                EXPECT_LT(huge, 1e308);
            }
        }

        // The natives on the shared generator: randomSeed makes the draws that follow known
        class RandomNatives : public ::testing::Test
        {
        protected:
            std::string output;

            InterpretResult run(const std::string& body)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);
                VM vm;
                ecs.setupVm(vm);
                vm.addNativeModule("random", RandomModule{});
                const InterpretResult result = vm.interpretFromText("import \"random\"\n" + body);
                output = vm.testOutput;
                return result;
            }
        };

        TEST_F(RandomNatives, RandomSeedGivesKnownDraws)
        {
            ASSERT_EQ(run("randomSeed(2026)\nfor (var i = 0; i < 5; i++) { __dprint(randomInt(1, 100)) }\n"
                          "randomSeed(2026.0)\n__dprint(randomInt(1, 100))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "52\n2\n35\n87\n42\n52\n");
        }

        TEST_F(RandomNatives, DrawsKeepTheirRanges)
        {
            ASSERT_EQ(run("randomSeed(1)\nvar ok = true\n"
                          "for (var i = 0; i < 5000; i++) {\n"
                          "    var u = random()\n    if (u < 0 or u >= 1) { ok = false }\n"
                          "    var r = randomRange(-3, 4.5)\n    if (r < -3 or r >= 4.5) { ok = false }\n"
                          "    var n = randomInt(-2, 2)\n    if (n < -2 or n > 2) { ok = false }\n"
                          "    var f = randomInt(0.9, 3.7)\n    if (f < 0 or f > 3) { ok = false }\n"
                          "}\n__dprint(ok)\n__dprint(randomInt(9, 9))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "true\n9\n");
        }

        TEST_F(RandomNatives, RandomIntRefusesMinAboveMax)
        {
            EXPECT_NE(run("randomInt(6, 1)\n"), InterpretResult::OK);
        }
    }
}
