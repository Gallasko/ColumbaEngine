#include "gtest/gtest.h"

#include "Compiler/vm.h"

#include "ECS/entitysystem.h"

#include "../../mocklogger.h"

#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace pg {
namespace test {

/**
 * What a script runs at O3, by the name the profiler gives each instruction: the shape of the
 * code, which the scripts of the testbench cannot see (they only see what it prints).
 */
class LoopShapes : public ::testing::Test
{
protected:
    std::map<std::string, uint64_t> run(const std::string& source, std::string& output)
    {
        EntitySystem ecs;
        ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

        VM vm;
        ecs.setupVm(vm);

        vm.profiler.setEnabled(true);

        EXPECT_EQ(vm.interpretFromText(source), InterpretResult::OK);

        output = vm.testOutput;

        std::map<std::string, uint64_t> counts;

        for (const auto& instruction : vm.profiler.getResultsSortedByCount())
            counts[instruction.opcodeName] += instruction.executionCount;

        return counts;
    }

    // With the decoder's fusion or without: what it fuses must not show (`paired`: the instructions
    // decoded to run with the next in one dispatch)
    InterpretResult runScript(const std::string& source, bool fusion, std::string& output, size_t* paired = nullptr)
    {
        EntitySystem ecs;
        ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

        VM vm;
        ecs.setupVm(vm);

        vm.enableDecodeFusion = fusion;

        const InterpretResult result = vm.interpretFromText(source);

        output = vm.testOutput;

        if (paired)
            *paired = vm.pairedInstructions;

        return result;
    }

    // What the script stopped on, read before the ECS goes and logs its own goodbyes
    std::string errorOf(const std::string& source, bool fusion)
    {
        MockLogger<TerminalSink> logger;

        EntitySystem ecs;
        ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

        VM vm;
        ecs.setupVm(vm);

        vm.enableDecodeFusion = fusion;

        EXPECT_EQ(vm.interpretFromText(source), InterpretResult::RUNTIME_ERROR);

        return logger.getLastMessage().message;
    }

    static uint64_t runs(const std::map<std::string, uint64_t>& counts, const std::string& name)
    {
        const auto it = counts.find(name);

        return it == counts.end() ? 0 : it->second;
    }

    static uint64_t runsOfElided(const std::map<std::string, uint64_t>& counts)
    {
        uint64_t total = 0;

        for (const auto& [name, count] : counts)
        {
            if (name.rfind("ELIDED", 0) == 0)
                total += count;
        }

        return total;
    }

    // The `v.push(x)` statements run as one instruction: OP_List_Push, or its local value read
    // inside it
    static uint64_t listPushes(const std::map<std::string, uint64_t>& counts)
    {
        return runs(counts, "OP_List_Push") + runs(counts, "FUSED_ListPush(L)");
    }

    // What the source prints at a level, the profiler off
    std::string printedAt(const std::string& source, VmOptimizationLevel level)
    {
        EntitySystem ecs;
        ecs.setVMOptimizationLevel(level);
        ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

        VM vm;
        ecs.setupVm(vm);

        EXPECT_EQ(vm.interpretFromText(source), InterpretResult::OK) << source;

        return vm.testOutput;
    }

    // What the source prints at O3, the same at O0 and O2
    void expectPrintsAtEveryLevel(const std::string& source, const std::string& output)
    {
        EXPECT_EQ(printedAt(source, VmOptimizationLevel::O0), output) << source;
        EXPECT_EQ(printedAt(source, VmOptimizationLevel::O2), output) << source;
        EXPECT_EQ(printedAt(source, VmOptimizationLevel::O3), output) << source;
    }
};

TEST_F(LoopShapes, ForLoopTestsAtTheBottom)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "for (var i = 0; i < 5; i++)\n"
        "{\n"
        "    __dprint(i)\n"
        "}\n", output);

    EXPECT_EQ(output, "0\n1\n2\n3\n4\n");

    EXPECT_EQ(runs(counts, "OP_Loop"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Loop"), 0u);

    // Only the jump into the loop, once
    EXPECT_EQ(runs(counts, "OP_Jump"), 1u);
}

TEST_F(LoopShapes, ForLoopWithContinueTestsAtTheBottom)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "for (var i = 0; i < 4; i++)\n"
        "{\n"
        "    if (i == 1)\n"
        "    {\n"
        "        continue\n"
        "    }\n"
        "\n"
        "    __dprint(i)\n"
        "}\n", output);

    EXPECT_EQ(output, "0\n2\n3\n");

    EXPECT_EQ(runs(counts, "OP_Loop"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Loop"), 0u);
}

TEST_F(LoopShapes, NestedForLoopsTestAtTheBottom)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "for (var i = 0; i < 2; i++)\n"
        "{\n"
        "    for (var j = 0; j < 2; j++)\n"
        "    {\n"
        "        __dprint(i * 10 + j)\n"
        "    }\n"
        "}\n", output);

    EXPECT_EQ(output, "0\n1\n10\n11\n");

    EXPECT_EQ(runs(counts, "OP_Loop"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Loop"), 0u);
}

TEST_F(LoopShapes, WhileLoopTestsAtTheBottom)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run(n)\n"
        "{\n"
        "    var i = 0\n"
        "    while (i < n)\n"
        "    {\n"
        "        __dprint(i)\n"
        "        i = i + 1\n"
        "    }\n"
        "}\n"
        "run(2)\n", output);

    EXPECT_EQ(output, "0\n1\n");

    EXPECT_EQ(runs(counts, "OP_Loop"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Loop"), 0u);
}

TEST_F(LoopShapes, ElidedInstructionsNeverRun)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var values = [1, 2, 3]\n"
        "    var seen = [0, 0, 0]\n"
        "\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        seen[i] = values[i] + 1\n"
        "    }\n"
        "\n"
        "    __dprint(seen[0])\n"
        "    __dprint(seen[2])\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "2\n4\n");

    EXPECT_GT(runs(counts, "FUSED_GetIndex(L,S)"), 0u);
    EXPECT_GT(runs(counts, "FUSED_SetIndex(L,S,S)"), 0u);
    EXPECT_EQ(runsOfElided(counts), 0u);
}

// A branch can land on a read whose producer is gone: it reaches what follows it
TEST_F(LoopShapes, BranchToAnElidedInstructionLandsOnTheNextOne)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var values = [\"a\", \"b\"]\n"
        "\n"
        "    for (var i = 0; i < 2; i++)\n"
        "    {\n"
        "        if (i == 1)\n"
        "        {\n"
        "            __dprint(\"one\")\n"
        "        }\n"
        "\n"
        "        __dprint(values[i])\n"
        "    }\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "a\none\nb\n");
    EXPECT_EQ(runsOfElided(counts), 0u);
}

// A fused branch on a constant keeps its target as a distance: the code it crosses got shorter
TEST_F(LoopShapes, FusedConstantBranchesCrossingElidedInstructions)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var words = [\"a\", \"b\", \"end\"]\n"
        "    var seen = [0, 0, 0]\n"
        "    var i = 0\n"
        "\n"
        "    while (words[i] != \"end\")\n"
        "    {\n"
        "        if (words[i] == \"a\")\n"
        "        {\n"
        "            seen[0] = words[i]\n"
        "            __dprint(seen[0])\n"
        "        }\n"
        "        else\n"
        "        {\n"
        "            seen[1] = words[i]\n"
        "            __dprint(seen[1])\n"
        "        }\n"
        "\n"
        "        i = i + 1\n"
        "    }\n"
        "\n"
        "    __dprint(i)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "a\nb\n2\n");
    EXPECT_EQ(runsOfElided(counts), 0u);
}

TEST_F(LoopShapes, AndInAnIfDropsNothingAfterItsTests)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run(a, b, c)\n"
        "{\n"
        "    if (a < 1 and b < 2 and c < 3)\n"
        "    {\n"
        "        __dprint(\"then\")\n"
        "    }\n"
        "    else\n"
        "    {\n"
        "        __dprint(\"else\")\n"
        "    }\n"
        "}\n"
        "run(0, 1, 2)\n"
        "run(0, 2, 2)\n"
        "run(1, 1, 2)\n", output);

    EXPECT_EQ(output, "then\nelse\nelse\n");

    EXPECT_EQ(runs(counts, "OP_Jump_If_False"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Jump_If_False"), 0u);
}

TEST_F(LoopShapes, AFieldOfALocalIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "class Point\n"
        "{\n"
        "    init(x, y)\n"
        "    {\n"
        "        this.x = x\n"
        "        this.y = y\n"
        "    }\n"
        "\n"
        "    sum()\n"
        "    {\n"
        "        return this.x + this.y\n"
        "    }\n"
        "}\n"
        "fun run()\n"
        "{\n"
        "    var p = Point(1, 2)\n"
        "    var total = 0\n"
        "\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        total = total + p.x + p.sum()\n"
        "    }\n"
        "\n"
        "    __dprint(total)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "12\n");

    // p.x once, before the loop (FieldHoisting: sum() writes no field), this.x and this.y on each call
    EXPECT_EQ(runs(counts, "FUSED_GetProperty(L)"), 7u);
    EXPECT_EQ(runs(counts, "OP_Get_Property"), 0u);
}

// What the fused read leaves to the generic one, the same with it and without it
TEST_F(LoopShapes, AFieldOfALocalReadsLikeAnyField)
{
    MockLogger<TerminalSink> logger;

    const std::vector<std::pair<std::string, std::string>> cases = {
        // One read, tables of two shapes in turn, then one that grows
        {"fun x(t)\n{\n    return t.x\n}\n"
         "fun run()\n{\n    var a = {x: 1}\n    var b = {y: 0, x: 2}\n    var c = {x: 3}\n"
         "    for (var i = 0; i < 3; i++)\n    {\n        __dprint(x(a) + x(b))\n    }\n"
         "    c.y = 1\n    __dprint(x(c))\n    __dprint(x(a))\n}\nrun()\n",
         "3\n3\n3\n3\n1\n"},

        // No such field
        {"fun x(t)\n{\n    return t.x == none\n}\nfun run()\n{\n    var a = {x: 1}\n    __dprint(x(a))\n    __dprint(x({y: 1}))\n}\nrun()\n",
         "false\ntrue\n"},

        // A method read as a value, kept past its instance
        {"class C\n{\n    init()\n    {\n        this.v = 5\n    }\n\n    get()\n    {\n        return this.v\n    }\n}\n"
         "fun bind()\n{\n    var c = C()\n    var m = c.get\n    return m\n}\n__dprint(bind()())\n",
         "5\n"},

        // A field that is its instance's last reference on the slot written over
        {"fun run()\n{\n    var n = {v: 1, next: {v: 2, next: {v: 3, next: none}}}\n    while (n != none)\n    {\n        __dprint(n.v)\n        n = n.next\n    }\n}\nrun()\n",
         "1\n2\n3\n"},

        // A string kept after what held it is gone
        {"fun run()\n{\n    var t = {s: \"a string long enough for the heap, not to be small\"}\n    var s = t.s\n    t = none\n    __dprint(s)\n}\nrun()\n",
         "a string long enough for the heap, not to be small\n"},

        // __get of a class and of a table, with the local alive after
        {"class G\n{\n    init()\n    {\n        this.real = 1\n    }\n\n    __get(name)\n    {\n        return name + \"!\"\n    }\n}\n"
         "fun run()\n{\n    var g = G()\n    __dprint(g.real)\n    __dprint(g.other)\n    __dprint(g.other)\n    __dprint(g.real)\n}\nrun()\n",
         "1\nother!\nother!\n1\n"},
        {"fun get(self, name)\n{\n    return name + \"?\"\n}\n"
         "fun run()\n{\n    var t = {real: 1}\n    t.__get = get\n    __dprint(t.real)\n    __dprint(t.other)\n    __dprint(t.real)\n}\nrun()\n",
         "1\nother?\n1\n"},

        // __get gives the list another value: the one indexed is the one read before it ran
        {"class K\n{\n    init(f)\n    {\n        this.f = f\n    }\n\n    __get(name)\n    {\n        var f = this.f\n        f()\n        return 0\n    }\n}\n"
         "fun run()\n{\n    var v = [1]\n    var r = K(fun()\n    {\n        v = [2]\n        return 0\n    })\n    __dprint(v[r.k])\n    __dprint(v[0])\n}\nrun()\n",
         "1\n2\n"},
    };

    for (const auto& [source, expected] : cases)
    {
        for (const bool fusion : {true, false})
        {
            std::string output;
            EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK) << source;
            EXPECT_EQ(output, expected) << source;
        }
    }
}

TEST_F(LoopShapes, AFieldOfWhatIsNoInstanceStops)
{
    MockLogger<TerminalSink> logger;

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript("fun run()\n{\n    var n = 1\n    return n.x\n}\nrun()\n", fusion, output), InterpretResult::RUNTIME_ERROR);
    }
}

TEST_F(LoopShapes, AnErrorSaysTheLineOfEachFunction)
{
    const std::string source =
        "fun f(x)\n"
        "{\n"
        "    var y = 1\n"
        "    return y + x\n"
        "}\n"
        "\n"
        "fun g(x)\n"
        "{\n"
        "    var z = 2\n"
        "    return f(x)\n"
        "}\n"
        "\n"
        "print(g(3))\n"
        "print(g(\"a\"))\n";

    for (const bool fusion : {true, false})
    {
        const std::string message = errorOf(source, fusion);
        EXPECT_NE(message.find("Operator + between two incompatible operand: int and string\n[line 4] in f\n[line 10] in g\n[line 14] in "), std::string::npos) << message;
    }
}

// Every message logged while it lives, for an error told over several
struct AllMessagesSink : public Logger::LogSink
{
    void processLog(const Logger::Info& log) override
    {
        std::lock_guard<std::mutex> guard(lock);
        text += log.message + "\n";
    }

    std::string text;
    std::mutex lock;
};

TEST_F(LoopShapes, ARecursionGoesDeep)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun depth(n)\n"
        "{\n"
        "    if (n == 0)\n"
        "        return 0\n"
        "    return 1 + depth(n - 1)\n"
        "}\n"
        "__dprint(depth(1000))\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "1000\n");
    }
}

TEST_F(LoopShapes, ARunawayRecursionStopsWhereItCalls)
{
    // Past the frames, and past the values when each frame holds many
    const std::string frames =
        "fun r(n)\n"
        "{\n"
        "    var a = n + 1\n"
        "    return r(a)\n"
        "}\n"
        "\n"
        "r(0)\n";

    // Each frame holds 600 operands waiting on the call: the values run out before the frames
    std::string wide = "fun w(n)\n{\n    return ";

    for (int i = 0; i < 600; ++i)
        wide += std::to_string(i) + " + (";

    wide += "w(n + 1)" + std::string(600, ')') + "\n}\n\nw(0)\n";

    for (const bool fusion : {true, false})
    {
        for (const auto& [source, function, line, scriptLine] : {std::tuple<std::string, std::string, int, int>{frames, "r", 4, 7}, {wide, "w", 3, 6}})
        {
            auto sink = Logger::registerSink<AllMessagesSink>();

            std::string output;
            EXPECT_EQ(runScript(source, fusion, output), InterpretResult::RUNTIME_ERROR);

            const std::string text = std::static_pointer_cast<AllMessagesSink>(sink)->text;
            Logger::removeSink(sink);

            EXPECT_NE(text.find("Stack overflow"), std::string::npos) << text;
            EXPECT_NE(text.find("[line " + std::to_string(line) + "] in " + function + "\n[line " + std::to_string(line) + "] in " + function), std::string::npos) << text;
            EXPECT_NE(text.find("[line " + std::to_string(scriptLine) + "] in "), std::string::npos) << text;
            EXPECT_EQ(text.find("[line 0]"), std::string::npos) << text;
        }
    }
}

TEST_F(LoopShapes, AnErrorInALoopSaysItsLine)
{
    const std::string source =
        "fun run()\n"
        "{\n"
        "    var v = [1, 2]\n"
        "    var s = 0\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        s = s + v[i]\n"
        "    }\n"
        "    return s\n"
        "}\n"
        "print(run())\n";

    for (const bool fusion : {true, false})
    {
        const std::string message = errorOf(source, fusion);
        EXPECT_NE(message.find("\n[line 7] in run\n[line 11] in "), std::string::npos) << message;
    }
}

TEST_F(LoopShapes, ALoopsLastLocalGoesWithItsIncrement)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var rows = [{v: 1}, {v: 2}, {v: 3}]\n"
        "    var total = 0\n"
        "\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        var r = rows[i]\n"
        "        total = total + r.v\n"
        "    }\n"
        "\n"
        "    for (var j = 2; j >= 0; j--)\n"
        "    {\n"
        "        var r = rows[j]\n"
        "        total = total * r.v\n"
        "    }\n"
        "\n"
        "    __dprint(total)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "36\n");

    EXPECT_EQ(runs(counts, "FUSED_Pop+IncrLocal"), 3u);
    EXPECT_EQ(runs(counts, "FUSED_Pop+DecrLocal"), 3u);
    EXPECT_EQ(runs(counts, "OP_PopN"), 0u);
    EXPECT_EQ(runs(counts, "FUSED_IncrLocal"), 0u);
    EXPECT_EQ(runs(counts, "FUSED_DecrLocal"), 0u);
}

// One local and nothing else to drop, the shape that stays a plain Pop
TEST_F(LoopShapes, ALoopsOnlyPopGoesWithItsIncrement)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var rows = [{v: 1}, {v: 2}, {v: 3}]\n"
        "\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        var r = rows[i]\n"
        "\n"
        "        if (r.v == 2)\n"
        "        {\n"
        "            __dprint(r.v)\n"
        "        }\n"
        "    }\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "2\n");

    EXPECT_EQ(runs(counts, "FUSED_Pop+IncrLocal"), 3u);
    EXPECT_EQ(runs(counts, "FUSED_IncrLocal"), 0u);
}

// The Pop of a statement merges with those of the locals that end its body: what the statement
// stores, and how, must not depend on being the last
TEST_F(LoopShapes, AWriteThatEndsABodyKeepsItsFusion)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var rows = [{v: 1}, {v: 2}, {v: 3}]\n"
        "    var seen = [0, 0, 0]\n"
        "    var total = 0\n"
        "\n"
        "    for (var i = 0; i < 3; i++)\n"
        "    {\n"
        "        var r = rows[i]\n"
        "        var d = r.v\n"
        "        total = total + d\n"
        "    }\n"
        "\n"
        "    for (var j = 0; j < 3; j++)\n"
        "    {\n"
        "        var r = rows[j]\n"
        "        var d = r.v\n"
        "        seen[j] = d * 2\n"
        "    }\n"
        "\n"
        "    var k = 0\n"
        "    while (k < 3)\n"
        "    {\n"
        "        var r = rows[k]\n"
        "        var d = r.v\n"
        "        k = k + d\n"
        "    }\n"
        "\n"
        "    __dprint(total)\n"
        "    __dprint(seen[2])\n"
        "    __dprint(k)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "6\n6\n3\n");

    EXPECT_EQ(runs(counts, "OP_Set_Local"), 0u);
    EXPECT_EQ(runs(counts, "OP_Set_Index"), 0u);
    EXPECT_EQ(runs(counts, "FUSED_SetIndex(L,S,S)"), 3u);
    EXPECT_EQ(runs(counts, "FUSED_Pop+IncrLocal"), 6u);
    EXPECT_EQ(runsOfElided(counts), 0u);
}

// A jump landing on the PopN comes with all of it to pop: it stays whole. `and` lands there with
// the value of the statement, as the assignment does
TEST_F(LoopShapes, APopNAJumpLandsOnIsNotReduced)
{
    MockLogger<TerminalSink> logger;

    const std::vector<std::pair<std::string, std::string>> cases = {
        {"fun run()\n{\n    var x = 0\n    for (var i = 0; i < 3; i++)\n    {\n        var k = i\n        k == 1 and (x = k + 4)\n    }\n    __dprint(x)\n}\nrun()\n",
         "5\n"},
        {"fun run()\n{\n    var x = 0\n    for (var i = 0; i < 3; i++)\n    {\n        var k = i\n        var m = k\n        k == 1 or (x = x + m)\n    }\n    __dprint(x)\n}\nrun()\n",
         "2\n"},
        {"fun run()\n{\n    var v = [0, 0, 0]\n    for (var i = 0; i < 3; i++)\n    {\n        var k = i\n        k == 1 and (v[k] = 9)\n    }\n    __dprint(v[1])\n}\nrun()\n",
         "9\n"},

        // A value that comes through no fused store, a heap value left in the slot
        {"fun id(x)\n{\n    return x\n}\nfun run()\n{\n    var s = \"\"\n    var i = 0\n    while (i < 2)\n    {\n        var k = i\n        var t = {a: k}\n        s = id(\"a string long enough to live on the heap\")\n        i++\n    }\n    __dprint(s)\n}\nrun()\n",
         "a string long enough to live on the heap\n"},
    };

    for (const auto& [source, expected] : cases)
    {
        for (const bool fusion : {true, false})
        {
            std::string output;
            EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK) << source;
            EXPECT_EQ(output, expected) << source;
        }
    }
}

// The increment is where `continue` lands, after what it popped itself: the Pop must stay on its own
TEST_F(LoopShapes, AContinueLandsOnTheIncrementAlone)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun run()\n"
        "{\n"
        "    var rows = [{v: 1}, {v: 2}, {v: 3}, {v: 4}]\n"
        "    var total = 0\n"
        "\n"
        "    for (var i = 0; i < 4; i++)\n"
        "    {\n"
        "        var r = rows[i]\n"
        "\n"
        "        if (r.v == 2)\n"
        "            continue\n"
        "\n"
        "        total = total + r.v\n"
        "    }\n"
        "\n"
        "    __dprint(total)\n"
        "}\n"
        "run()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "8\n");
    }
}

TEST_F(LoopShapes, AnIncrementOfWhatIsNoNumberStopsAfterThePop)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun run()\n"
        "{\n"
        "    var i = \"text\"\n"
        "    while (true)\n"
        "    {\n"
        "        var kept = {v: 1}\n"
        "        __dprint(kept.v)\n"
        "        i++\n"
        "    }\n"
        "}\n"
        "run()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::RUNTIME_ERROR);
        EXPECT_EQ(output, "1\n");
    }
}

TEST_F(LoopShapes, ARowIndexedByALocalIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var t = [[\"ab\", \"cd\"], [\"ef\", \"gh\"]]\n"
        "    var s = \"\"\n"
        "    for (var j = 0; j < 2; j++)\n"
        "    {\n"
        "        for (var i = 0; i < 2; i++)\n"
        "        {\n"
        "            for (var k = 0; k < 2; k++)\n"
        "            {\n"
        "                s = s + t[j][i][k]\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    __dprint(s)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "abcdefgh\n");

    // t[j] is read once a turn of j (RowHoisting), its rows by the locals
    EXPECT_GE(runs(counts, "FUSED_GetIndex(S,L)"), 8u);
    EXPECT_EQ(runs(counts, "OP_Get_Index"), 0u);
}

// What the fused read leaves to the generic one, the same with it and without it
TEST_F(LoopShapes, ARowIndexedByALocalReadsLikeAnyIndex)
{
    MockLogger<TerminalSink> logger;

    const std::vector<std::pair<std::string, std::string>> cases = {
        // Rows of a list, a small string, a heap string: in range, from the end, past either end
        {"fun run()\n{\n    var t = [[1, 2], \"abc\", \"a string long enough for the heap\"]\n"
         "    for (var j = 0; j < 3; j++)\n    {\n        for (var i = -4; i < 4; i++)\n        {\n            __dprint(t[j][i])\n        }\n    }\n}\nrun()\n",
         "none\nnone\n1\n2\n1\n2\nnone\nnone\n"
         "none\na\nb\nc\na\nb\nc\nnone\n"
         "h\ne\na\np\na\n \ns\nt\n"},

        // What is indexed is its target's last reference: a list and a string just made
        {"import \"string\"\nfun list(n)\n{\n    return [n, n + 1]\n}\nfun text(n)\n{\n    return \"heap string number \" + toString(n)\n}\n"
         "fun run()\n{\n    var i = 1\n    __dprint(list(5)[i])\n    __dprint(text(7)[i])\n    var k = 19\n    __dprint(text(7)[k])\n}\nrun()\n",
         "6\ne\n7\n"},

        // A row that is a table: its key is the local
        {"fun run()\n{\n    var t = [{a: 1, b: 2}]\n    var k = \"b\"\n    var j = 0\n    __dprint(t[j][k])\n    var n = 3\n    __dprint(t[j][n])\n}\nrun()\n",
         "2\nnone\n"},

        // The row is a list kept elsewhere too, read after the fused read let go of its own
        {"fun run()\n{\n    var row = [7, 8]\n    var t = [row]\n    var i = 1\n    var j = 0\n    __dprint(t[j][i])\n    t = none\n    __dprint(row[i])\n}\nrun()\n",
         "8\n8\n"},
    };

    for (const auto& [source, expected] : cases)
    {
        for (const bool fusion : {true, false})
        {
            std::string output;
            EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK) << source;
            EXPECT_EQ(output, expected) << source;
        }
    }

    // What cannot be indexed, or not by that, stops the script either way
    const std::vector<std::string> stops = {
        "fun run()\n{\n    var t = [5]\n    var i = 0\n    var j = 0\n    return t[j][i]\n}\nrun()\n",
        "fun run()\n{\n    var t = [[1, 2]]\n    var i = 0.5\n    var j = 0\n    return t[j][i]\n}\nrun()\n",
        "fun run()\n{\n    var t = [\"abc\"]\n    var i = \"x\"\n    var j = 0\n    return t[j][i]\n}\nrun()\n",
    };

    for (const auto& source : stops)
    {
        for (const bool fusion : {true, false})
        {
            std::string output;
            EXPECT_EQ(runScript(source, fusion, output), InterpretResult::RUNTIME_ERROR) << source;
        }
    }
}

TEST_F(LoopShapes, ComparingWithNoneIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun run()\n"
        "{\n"
        "    var t = [1, 2, 3]\n"
        "    var found = 0\n"
        "    for (var i = 0; i < 5; i++)\n"
        "    {\n"
        "        if (t[i] != none)\n"
        "        {\n"
        "            found++\n"
        "        }\n"
        "        var x = t[i]\n"
        "        if (x == none)\n"
        "        {\n"
        "            found = found + 10\n"
        "        }\n"
        "    }\n"
        "    __dprint(found)\n"
        "}\n"
        "run()\n", output);

    EXPECT_EQ(output, "23\n");

    // Each compare is one instruction; only the implicit returns push a none of their own
    EXPECT_EQ(runs(counts, "FUSED_NotEqual(S,C)->Branch"), 5u);
    EXPECT_EQ(runs(counts, "FUSED_Equal(L,C)->Branch"), 5u);
    EXPECT_LE(runs(counts, "OP_None"), 2u);
}

TEST_F(LoopShapes, NoneComparesTheSameFused)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun run()\n"
        "{\n"
        "    var values = [none, 0, false, \"\", \"none\", [], {a: 1}, 0.0]\n"
        "    for (var v : values)\n"
        "    {\n"
        "        __dprint(v == none)\n"
        "        __dprint(v != none)\n"
        "        var kept = none == v\n"
        "        __dprint(kept)\n"
        "    }\n"
        "    var t = {a: 1}\n"
        "    __dprint(t[\"b\"] == none)\n"
        "    __dprint(none == none)\n"
        "}\n"
        "run()\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, plain);
    EXPECT_EQ(fused.substr(0, 15), "true\nfalse\ntrue");
}

TEST_F(LoopShapes, TwoSmallStringsMakeOne)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "import \"string\"\n"
        "fun run()\n"
        "{\n"
        "    var s = \"\"\n"
        "    var word = \"hello world\"\n"
        "    for (var i = 0; i < 5; i++)\n"
        "    {\n"
        "        s += word[i]\n"
        "    }\n"
        "    __dprint(s)\n"
        "    __dprint(s == \"hello\")\n"
        "    __dprint(strlen(s))\n"
        "    var t = {hello: 1, abcdef: 2}\n"
        "    __dprint(t[s])\n"
        "    __dprint(t[\"abc\" + \"def\"])\n"
        "    __dprint(\"ab\" + \"cde\" == \"abcde\")\n"
        "    __dprint(\"\" + \"\" == \"\")\n"
        "    __dprint(strlen(\"\" + \"x\"))\n"
        "    __dprint(\"abc\" + \"def\")\n"
        "}\n"
        "run()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "hello\ntrue\n5\n1\n2\ntrue\ntrue\n1\nabcdef\n");
    }
}

TEST_F(LoopShapes, WhatHasNoNumberIsEqualByItsBits)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun run()\n"
        "{\n"
        "    var long = \"hello \" + \"world\"\n"
        "    var values = [\" \", \"a\", \"\", \"hello world\", long, true, false, none, 1, 1.0, 0.5, [], {a: 1}]\n"
        "    var out = \"\"\n"
        "    for (var a : values)\n"
        "    {\n"
        "        for (var b : values)\n"
        "        {\n"
        "            if (a == b)\n"
        "                out += \"=\"\n"
        "            else\n"
        "                out += \".\"\n"
        "            var kept = a != b\n"
        "            if (kept)\n"
        "                out += \"!\"\n"
        "        }\n"
        "        out += \"|\"\n"
        "    }\n"
        "    __dprint(out)\n"
        "    __dprint(long == \"hello world\")\n"
        "    __dprint(\" \" == \" \")\n"
        "    __dprint(true != false)\n"
        "}\n"
        "run()\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, plain);
    EXPECT_NE(fused.find("\ntrue\ntrue\ntrue\n"), std::string::npos) << fused;
}

TEST_F(LoopShapes, ALoopsStepAndItsTestAreOneDispatch)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun run(n, top, far, half)\n"
        "{\n"
        "    var total = 0\n"
        "    for (var i = 0; i < n; i++)\n"
        "    {\n"
        "        for (var x = -1; x < 2; x++)\n"
        "        {\n"
        "            total += i * x + 1\n"
        "        }\n"
        "    }\n"
        "    for (var k = top; k >= 0; k--)\n"
        "    {\n"
        "        if (k == 2)\n"
        "            continue\n"
        "        total += k\n"
        "    }\n"
        "    for (var j = 0; j < far; j++)\n"
        "    {\n"
        "        if (j > 2)\n"
        "            break\n"
        "        total += j\n"
        "    }\n"
        "    for (var d = half; d < 3; d++)\n"
        "    {\n"
        "        total += 1\n"
        "    }\n"
        "    for (var c = 0; c < 100000; c++)\n"
        "    {\n"
        "        if (c >= n)\n"
        "            break\n"
        "    }\n"
        "    __dprint(total)\n"
        "}\n"
        "run(4, 3, 100000, 0.5)\n";

    std::string fused, plain;
    size_t paired = 0, pairedWithout = 0;
    EXPECT_EQ(runScript(source, true, fused, &paired), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain, &pairedWithout), InterpretResult::OK);

    EXPECT_EQ(fused, "22\n");
    EXPECT_EQ(plain, fused);
    EXPECT_GE(paired, 4u);
    EXPECT_EQ(pairedWithout, 0u);
}

TEST_F(LoopShapes, AnIndexComparedWithAConstantReadsLikeAnyIndex)
{
    MockLogger<TerminalSink> logger;

    // Spaces and others: a long string, a small one, a vector, a table and a __get, read past both
    // ends; a vector read past its end and the table go the generic way, the __get calls a function
    const std::string source =
        "var reads = 0\n"
        "class Spaces\n"
        "{\n"
        "    __get(key)\n"
        "    {\n"
        "        reads = reads + 1\n"
        "        return \" \"\n"
        "    }\n"
        "}\n"
        "fun count(t, n)\n"
        "{\n"
        "    var spaces = 0\n"
        "    var others = 0\n"
        "    for (var i = -n; i < n; i++)\n"
        "    {\n"
        "        if (t[i] == \" \")\n"
        "            spaces += 1\n"
        "        else if (t[i] != \"x\")\n"
        "            others += 1\n"
        "    }\n"
        "    return spaces * 1000 + others\n"
        "}\n"
        "__dprint(count(\"a b c d e\", 10))\n"
        "__dprint(count(\"a b\", 4))\n"
        "__dprint(count([\" \", \"x\", 1, none, \" \"], 6))\n"
        "var t = {a: 1}\n"
        "t[0] = \" \"\n"
        "t[1] = \"y\"\n"
        "__dprint(count(t, 2))\n"
        "__dprint(count(Spaces(), 2))\n"
        "__dprint(reads)\n";

    std::string fused, plain;
    size_t paired = 0;
    EXPECT_EQ(runScript(source, true, fused, &paired), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(plain, fused);
    EXPECT_EQ(fused, "8012\n2006\n4006\n1003\n4000\n4\n");
    EXPECT_GE(paired, 2u);
}

TEST_F(LoopShapes, AnOrInAnIfRunsAsItsValue)
{
    MockLogger<TerminalSink> logger;

    // Each shape tested by an `if` and by its value, operands of every kind, in the order they run
    const std::string source =
        "var log = \"\"\n"
        "fun at(name, v)\n"
        "{\n"
        "    log = log + name\n"
        "    return v\n"
        "}\n"
        "var values = [true, false, none, 0, 1, \"\", \"x\"]\n"
        "for (var a = 0; a < 7; a++)\n"
        "{\n"
        "    for (var b = 0; b < 7; b++)\n"
        "    {\n"
        "        for (var c = 0; c < 3; c++)\n"
        "        {\n"
        "            var x = values[a]\n"
        "            var y = values[b]\n"
        "            var z = values[c]\n"
        "            var line = \"\"\n"
        "            log = \"\"\n"
        "            if (at(\"a\", x) or at(\"b\", y))\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            if (at(\"a\", x) or at(\"b\", y) or at(\"c\", z))\n"
        "                line = line + \"T\"\n"
        "            if ((at(\"a\", x) and at(\"b\", y)) or at(\"c\", z))\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            if (at(\"a\", x) or (at(\"b\", y) and at(\"c\", z)))\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            if ((at(\"a\", x) or at(\"b\", y)) and at(\"c\", z))\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            var ifs = line + log\n"
        "            line = \"\"\n"
        "            log = \"\"\n"
        "            var v = at(\"a\", x) or at(\"b\", y)\n"
        "            if (v)\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            v = at(\"a\", x) or at(\"b\", y) or at(\"c\", z)\n"
        "            if (v)\n"
        "                line = line + \"T\"\n"
        "            v = (at(\"a\", x) and at(\"b\", y)) or at(\"c\", z)\n"
        "            if (v)\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            v = at(\"a\", x) or (at(\"b\", y) and at(\"c\", z))\n"
        "            if (v)\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            v = (at(\"a\", x) or at(\"b\", y)) and at(\"c\", z)\n"
        "            if (v)\n"
        "                line = line + \"T\"\n"
        "            else\n"
        "                line = line + \"F\"\n"
        "            if (ifs != line + log)\n"
        "                __dprint(ifs + \" \" + line + log)\n"
        "        }\n"
        "    }\n"
        "}\n"
        "__dprint(\"done\")\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, "done\n");
    EXPECT_EQ(plain, fused);

    // Every operand of the `or` leaves on its own: no value is kept to be tested again
    std::string output;
    const auto counts = run(
        "fun inside(i, j, n)\n"
        "{\n"
        "    if (i < 0 or j < 0 or i >= n or j >= n)\n"
        "        return 0\n"
        "    return 1\n"
        "}\n"
        "var total = 0\n"
        "for (var i = -1; i < 4; i++)\n"
        "    total += inside(i, 1, 3) + inside(1, i, 3)\n"
        "__dprint(total)\n", output);

    EXPECT_EQ(output, "6\n");
    EXPECT_EQ(runs(counts, "OP_Jump_If_False"), 0u);
    EXPECT_EQ(runs(counts, "OP_Long_Jump_If_False"), 0u);
}

TEST_F(LoopShapes, ALenOfALocalIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "import \"algorithm\"\n"
        "fun measure(v, t, i)\n"
        "{\n"
        "    return len(v) * 100 + len(t[i])\n"
        "}\n"
        "var total = 0\n"
        "for (var k = 0; k < 10; k++)\n"
        "    total += measure([1, 2, 3], [[1], \"ab\"], k % 2)\n"
        "__dprint(total)\n", output);

    EXPECT_EQ(output, "3015\n");
    EXPECT_EQ(runs(counts, "FUSED_Len(L)"), 10u);
    EXPECT_EQ(runs(counts, "FUSED_Len(L[L])"), 10u);
    EXPECT_EQ(runs(counts, "OP_Call"), 10u);
}

TEST_F(LoopShapes, ALenReadInPlaceMeasuresLikeTheCall)
{
    MockLogger<TerminalSink> logger;

    // A vector, a small and a long string, a table, a row of each and one past the end (none): what
    // is not measured in place goes to the native as it was
    const std::string source =
        "import \"algorithm\"\n"
        "fun measure(v)\n"
        "{\n"
        "    return len(v)\n"
        "}\n"
        "fun measureRow(t, i)\n"
        "{\n"
        "    return len(t[i])\n"
        "}\n"
        "var t = {a: 1, b: 2}\n"
        "var rows = [[1, 2], \"abc\", \"a long string, longer than a small one\", t, []]\n"
        "for (var i = 0; i < 5; i++)\n"
        "{\n"
        "    __dprint(measure(rows[i]))\n"
        "    __dprint(measureRow(rows, i))\n"
        "    __dprint(__len(rows[i]))\n"
        "}\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, "2\n2\n2\n3\n3\n3\n38\n38\n38\n2\n2\n2\n0\n0\n0\n");
    EXPECT_EQ(plain, fused);

    // What is not a vector, a string or a table stops the script the same, a row past the end too
    for (const std::string call : {"measure(5)", "measureRow(rows, 7)", "measureRow(rows, -9)"})
    {
        const std::string stops =
            "import \"algorithm\"\n"
            "fun measure(v)\n{\n    return len(v)\n}\n"
            "fun measureRow(t, i)\n{\n    return len(t[i])\n}\n"
            "var rows = [[1, 2], \"abc\"]\n"
            "__dprint(" + call + ")\n";

        // The script's own number differs from one VM to the next
        const std::string withFusion = errorOf(stops, true);
        const std::string without = errorOf(stops, false);
        EXPECT_EQ(withFusion.substr(0, withFusion.find("<script")), without.substr(0, without.find("<script"))) << call;
        EXPECT_NE(withFusion.find("len expects"), std::string::npos) << withFusion;
    }
}

TEST_F(LoopShapes, ALenThatIsNotTheNativeIsCalled)
{
    MockLogger<TerminalSink> logger;

    // The script's own `len`, and the native's global given another function as the script runs
    const std::string source =
        "fun len(v)\n"
        "{\n"
        "    return 42\n"
        "}\n"
        "fun measure(v)\n"
        "{\n"
        "    return len(v)\n"
        "}\n"
        "__dprint(measure([1, 2]))\n"
        "__dprint(measure(\"abc\"))\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, "42\n42\n");
    EXPECT_EQ(plain, fused);
}

TEST_F(LoopShapes, AnElementOfAGlobalListIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "var xs = [1, 2, 3, 4]\n"
        "fun sum()\n"
        "{\n"
        "    var total = 0\n"
        "    for (var j = 0; j < 4; j++)\n"
        "        total += xs[j]\n"
        "    return total\n"
        "}\n"
        "__dprint(sum())\n", output);

    EXPECT_EQ(output, "10\n");
    EXPECT_EQ(runs(counts, "FUSED_GetIndex(G,L)"), 4u);
    EXPECT_EQ(runs(counts, "FUSED_GetIndex(S,L)"), 0u);
}

TEST_F(LoopShapes, AnElementOfAGlobalReadsLikeTheTwoReads)
{
    MockLogger<TerminalSink> logger;

    // A list, the global given another list between reads, a table by its integer keys, a string,
    // positions past either end of each
    const std::string source =
        "import \"string\"\n"
        "var g = [10, 20, 30]\n"
        "fun at(j)\n"
        "{\n"
        "    return g[j]\n"
        "}\n"
        "var out = \"\"\n"
        "for (var j = -1; j < 4; j++)\n"
        "    out = out + toString(at(j)) + \",\"\n"
        "g = [7]\n"
        "out = out + toString(at(0)) + \",\"\n"
        "g = {}\n"
        "g[0] = 5\n"
        "g[2] = 6\n"
        "for (var j = 0; j < 3; j++)\n"
        "    out = out + toString(at(j)) + \",\"\n"
        "g = \"abc\"\n"
        "for (var j = -1; j < 4; j++)\n"
        "    out = out + toString(at(j)) + \",\"\n"
        "__dprint(out)\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(plain, fused);
    EXPECT_EQ(fused, "30,10,20,30,none,7,5,none,6,c,a,b,c,none,\n");

    // A global not defined stops the script the same, on the line that reads it
    const std::string stops =
        "fun at(j)\n{\n    return missing[j]\n}\n"
        "__dprint(at(0))\n";

    const std::string withFusion = errorOf(stops, true);
    const std::string without = errorOf(stops, false);
    EXPECT_EQ(withFusion.substr(0, withFusion.find("<script")), without.substr(0, without.find("<script")));
    EXPECT_NE(withFusion.find("[line 3]"), std::string::npos) << withFusion;
}

TEST_F(LoopShapes, AForInOverAListIsOneInstructionAnElement)
{
    MockLogger<TerminalSink> logger;

    std::string output;
    const auto counts = run(
        "fun sum(list)\n"
        "{\n"
        "    var total = 0\n"
        "    for (var x : list)\n"
        "        total = total + x\n"
        "    return total\n"
        "}\n"
        "__dprint(sum([1, 2, 3, 4, 5]))\n", output);

    EXPECT_EQ(output, "15\n");

    // Five elements and the end, which the step sees
    EXPECT_EQ(runs(counts, "FUSED_ForInList"), 6u);
    EXPECT_EQ(runs(counts, "FUSED_Less(L,L)->Branch"), 1u);
    EXPECT_EQ(runs(counts, "OP_Table_At"), 0u);
    EXPECT_EQ(runs(counts, "FUSED_IncrLocal"), 0u);
}

TEST_F(LoopShapes, AForInOverAListRunsAsTheStep)
{
    MockLogger<TerminalSink> logger;

    // Lists of numbers, strings and lists; empty; break and continue; nested; a table's keys; a list
    // grown as it is walked (a for-in walks the length it had at the start); an element the list
    // lets go of while the loop holds it; a for-in at the top level
    const std::string source =
        "import \"string\"\n"
        "import \"algorithm\"\n"
        "fun run()\n"
        "{\n"
        "    var out = \"\"\n"
        "    for (var s : [\"a\", \"a long string, longer than a small one\", 3])\n"
        "        out = out + toString(s) + \",\"\n"
        "    for (var e : [])\n"
        "        out = out + \"never\"\n"
        "    for (var n : [1, 2, 3, 4, 5, 6])\n"
        "    {\n"
        "        if (n == 2)\n"
        "            continue\n"
        "        if (n == 5)\n"
        "            break\n"
        "        out = out + toString(n) + \",\"\n"
        "    }\n"
        "    for (var row : [[1, 2], [], [3]])\n"
        "    {\n"
        "        for (var v : row)\n"
        "            out = out + toString(v) + \";\"\n"
        "        out = out + \"|\"\n"
        "    }\n"
        "    var t = {a: 1, b: 2}\n"
        "    for (var k : t)\n"
        "        out = out + k + toString(t[k])\n"
        "    var grow = [1]\n"
        "    for (var g : grow)\n"
        "    {\n"
        "        if (len(grow) < 4)\n"
        "            grow.push(g + 1)\n"
        "        out = out + toString(g)\n"
        "    }\n"
        "    var held = [[7, 8]]\n"
        "    for (var h : held)\n"
        "    {\n"
        "        held[0] = 0\n"
        "        out = out + toString(h[1])\n"
        "    }\n"
        "    return out\n"
        "}\n"
        "__dprint(run())\n"
        "var top = 0\n"
        "for (var y : [4, 5])\n"
        "    top = top + y\n"
        "__dprint(top)\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(plain, fused);
    EXPECT_EQ(fused, "a,a long string, longer than a small one,3,1,3,4,1;2;||3;|a1b218\n9\n");

    // A list emptied as it is walked stops the script the same, where the step reads past its end
    const std::string stops =
        "import \"algorithm\"\n"
        "fun run()\n{\n    var shrink = [1, 2, 3]\n    for (var x : shrink)\n        shrink.pop()\n}\n"
        "run()\n";

    const std::string withFusion = errorOf(stops, true);
    const std::string without = errorOf(stops, false);
    EXPECT_EQ(withFusion.substr(0, withFusion.find("<script")), without.substr(0, without.find("<script")));
    EXPECT_NE(withFusion.find("[line 5]"), std::string::npos) << withFusion;
}

TEST_F(LoopShapes, ARowOfARowReadsLikeTwoReads)
{
    MockLogger<TerminalSink> logger;

    // A grid of vectors, of strings, of tables, a table of vectors; rows from the end, elements
    // read past every end and before them
    const std::string source =
        "import \"string\"\n"
        "fun at(t, i, j)\n"
        "{\n"
        "    return t[i][j]\n"
        "}\n"
        "var grids = [[[1, 2], [3, 4, 5]], [\"ab\", \"cde\"], [{a: 1}, {b: 2}]]\n"
        "var table = {}\n"
        "table[0] = [7, 8]\n"
        "grids.push(table)\n"
        "var out = \"\"\n"
        "for (var g = 0; g < 4; g++)\n"
        "{\n"
        "    for (var i = -1; i < 2; i++)\n"
        "    {\n"
        "        for (var j = -1; j < 4; j++)\n"
        "        {\n"
        "            if (g != 3 or i == 0)\n"
        "                out = out + toString(at(grids[g], i, j)) + \",\"\n"
        "        }\n"
        "    }\n"
        "}\n"
        "__dprint(out)\n";

    std::string fused, plain;
    size_t paired = 0;
    EXPECT_EQ(runScript(source, true, fused, &paired), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(plain, fused);
    EXPECT_EQ(fused, "5,3,4,5,none,2,1,2,none,none,5,3,4,5,none,"
                     "e,c,d,e,none,b,a,b,none,none,e,c,d,e,none,"
                     "none,none,none,none,none,none,none,none,none,none,none,none,none,none,none,"
                     "8,7,8,none,none,\n");
    EXPECT_GE(paired, 1u);
}


// The pairs the decoder makes of two instructions (decoded_chunk.cpp, pairRules): each source runs
// the same with them and without, and some pair was made
class DecodedPairs : public LoopShapes
{
protected:
    void expectSameWithPairs(const std::string& source, const std::string& expected)
    {
        std::string fused, plain;
        size_t paired = 0;

        EXPECT_EQ(runScript(source, true, fused, &paired), InterpretResult::OK) << source;
        EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK) << source;

        EXPECT_EQ(fused, expected) << source;
        EXPECT_EQ(plain, expected) << source;
        EXPECT_GE(paired, 1u) << source;
    }
};

// `t[i].f`
TEST_F(DecodedPairs, AFieldOfARowReadsLikeAnyField)
{
    MockLogger<TerminalSink> logger;

    // Rows of an instance, a table, a table without the field
    expectSameWithPairs(
        "class P\n{\n    init(v)\n    {\n        this.v = v\n    }\n}\n"
        "fun run()\n{\n    var t = [P(1), {v: 2}, {w: 3}]\n"
        "    for (var i = 0; i < 3; i++)\n    {\n        __dprint(t[i].v)\n    }\n}\nrun()\n",
        "1\n2\nnone\n");

    // A row whose class answers the fields it lacks
    expectSameWithPairs(
        "class G\n{\n    init()\n    {\n        this.real = 1\n    }\n\n    __get(name)\n    {\n        return name + \"!\"\n    }\n}\n"
        "fun run()\n{\n    var t = [G()]\n    var i = 0\n    __dprint(t[i].real)\n    __dprint(t[i].other)\n}\nrun()\n",
        "1\nother!\n");

    // The field kept after the list that held its row is gone
    expectSameWithPairs(
        "fun run()\n{\n    var t = [{s: \"a string long enough for the heap, not to be small\"}]\n    var i = 0\n"
        "    var s = t[i].s\n    t = none\n    __dprint(s)\n}\nrun()\n",
        "a string long enough for the heap, not to be small\n");

    // A row that is no instance stops the script either way
    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript("fun run()\n{\n    var t = [5]\n    var i = 0\n    return t[i].v\n}\nrun()\n", fusion, output), InterpretResult::RUNTIME_ERROR);
    }
}

// `a.f < b.f` and the other compares, the field on the right read where it stands
TEST_F(DecodedPairs, AFieldComparedComparesLikeTheField)
{
    MockLogger<TerminalSink> logger;

    expectSameWithPairs(
        "fun cmp(a, b)\n{\n    var out = \"\"\n"
        "    if (a.f < b.f)\n    {\n        out = out + \"<\"\n    }\n"
        "    if (a.f <= b.f)\n    {\n        out = out + \"l\"\n    }\n"
        "    if (a.f > b.f)\n    {\n        out = out + \">\"\n    }\n"
        "    if (a.f >= b.f)\n    {\n        out = out + \"g\"\n    }\n"
        "    if (a.f == b.f)\n    {\n        out = out + \"=\"\n    }\n"
        "    if (a.f != b.f)\n    {\n        out = out + \"!\"\n    }\n"
        "    return out\n}\n"
        "__dprint(cmp({f: 1}, {f: 2}))\n"
        "__dprint(cmp({f: 2}, {f: 2}))\n"
        "__dprint(cmp({f: 3}, {f: 2}))\n"
        "__dprint(cmp({f: 1.5}, {f: 1}))\n",
        "<l!\nlg=\n>g!\n>g!\n");

    // Equal or not, of what has no order: none, strings, a number and a string
    expectSameWithPairs(
        "fun same(a, b)\n{\n    if (a.f == b.f)\n    {\n        return \"same\"\n    }\n    return \"other\"\n}\n"
        "__dprint(same({f: none}, {g: 1}))\n"
        "__dprint(same({f: \"ab\"}, {f: \"ab\"}))\n"
        "__dprint(same({f: 1}, {f: \"1\"}))\n",
        "same\nsame\nother\n");
}

// `return x`: what a function gives back read, made or worked out with its return
TEST_F(DecodedPairs, AReturnGivesWhatWasRead)
{
    MockLogger<TerminalSink> logger;

    expectSameWithPairs(
        "class P\n{\n    init(v)\n    {\n        this.v = v\n    }\n\n    field()\n    {\n        return this.v\n    }\n}\n"
        "fun local(a)\n{\n    var b = a\n    return b\n}\n"
        "fun small()\n{\n    return 7\n}\n"
        "fun big()\n{\n    return 100000\n}\n"
        "fun yes()\n{\n    return true\n}\n"
        "fun no()\n{\n    return false\n}\n"
        "fun nothing()\n{\n    return none\n}\n"
        "fun ends()\n{\n    var x = 1\n}\n"
        "fun add(a, b)\n{\n    return a + b\n}\n"
        "fun sub(a, b)\n{\n    return a - b\n}\n"
        "fun mul(a, b)\n{\n    return a * b\n}\n"
        "fun fib(n)\n{\n    if (n < 2)\n    {\n        return n\n    }\n    return fib(n - 1) + fib(n - 2)\n}\n"
        // Called through a local: FunctionInlining folds a call by the name of a one-return function
        "fun run()\n{\n"
        "    var f = local\n    __dprint(f(3))\n"
        "    f = small\n    __dprint(f())\n"
        "    f = big\n    __dprint(f())\n"
        "    f = yes\n    __dprint(f())\n"
        "    f = no\n    __dprint(f())\n"
        "    f = nothing\n    __dprint(f())\n"
        "    f = ends\n    __dprint(f())\n"
        "    f = add\n    __dprint(f(2, 3))\n"
        "    f = sub\n    __dprint(f(2, 3))\n"
        "    f = mul\n    __dprint(f(2, 3))\n"
        "    f = add\n    __dprint(f(\"a string long enough for the heap\", \"!\"))\n"
        "}\n"
        "run()\n"
        "__dprint(P(9).field())\n"
        "__dprint(fib(15))\n",
        "3\n7\n100000\ntrue\nfalse\nnone\nnone\n5\n-1\n6\na string long enough for the heap!\n9\n610\n");
}

// `o.f = x;`: the write and its Pop, a __set it runs coming back to the Pop. A write from outside
// goes to __set even for a field the object has (`s.log = ...`); only the class's own methods write past it
TEST_F(DecodedPairs, AFieldWrittenAsAStatementWrites)
{
    MockLogger<TerminalSink> logger;

    expectSameWithPairs(
        "import \"string\"\n"
        "class S\n{\n    init()\n    {\n        this.log = \"\"\n    }\n\n"
        "    __set(name, value)\n    {\n        this.log = this.log + name + \"=\" + toString(value) + \";\"\n        return value\n    }\n}\n"
        "fun run()\n{\n    var t = {}\n    t.a = 1\n    t.b = t.a + 1\n    t.a = 5\n"
        "    var s = S()\n    s.x = 5\n    s.y = 6\n    s.log = s.log + \"end\"\n"
        "    __dprint(t.a + t.b)\n    __dprint(s.log)\n    __dprint(s.x)\n}\nrun()\n",
        "7\nx=5;y=6;log=x=5;y=6;end;\nnone\n");
}

// A for-in's element of a list read where it is (fusedTableAtLocals), a table's keys left to Table_At,
// a list grown as it is walked (a for-in walks the length it had at the start); a local tested by a
// popping jump (fusedLocalJumpIfFalse); a loop body's locals popped then back to its test
TEST_F(DecodedPairs, AForInAndAWhileOnALocalRunAsBefore)
{
    MockLogger<TerminalSink> logger;

    expectSameWithPairs(
        "import \"string\"\n"
        "import \"algorithm\"\n"
        "fun run()\n{\n    var list = [1, 2, 3]\n    var s = 0\n    for (var x : list)\n    {\n        var y = x * 2\n        s = s + y\n    }\n"
        "    var t = {a: 1, b: 2}\n    var keys = \"\"\n    for (var k : t)\n        keys = keys + k\n"
        "    var grow = [1]\n    var seen = 0\n    for (var g : grow)\n    {\n        seen = seen + g\n        if (len(grow) < 4)\n            grow.push(g + 1)\n    }\n"
        "    var going = true\n    var n = 0\n    while (going)\n    {\n        var step = 1\n        n = n + step\n        going = n < 5\n    }\n"
        "    __dprint(s)\n    __dprint(keys)\n    __dprint(seen)\n    __dprint(n)\n}\nrun()\n",
        "12\nab\n1\n5\n");
}

// A method call keeps what it found for the shape and class it ran on (InvokeCache): two classes
// in turn at one call, a field added that hides the method, a new instance of the first class, a
// table's len and a list's, each as without the cache
TEST_F(LoopShapes, AMethodCallKnowsTheClassAndShapeItRanOn)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "import \"string\"\n"
        "class A\n{\n    init()\n    {\n        this.v = 1\n    }\n\n    m()\n    {\n        return \"A\" + toString(this.v)\n    }\n}\n"
        "class B\n{\n    init()\n    {\n        this.v = 2\n    }\n\n    m()\n    {\n        return \"B\" + toString(this.v)\n    }\n}\n"
        "fun call(o)\n{\n    return o.m()\n}\n"
        "fun shadow()\n{\n    return \"field\"\n}\n"
        "fun run()\n{\n    var a = A()\n    var b = B()\n    var out = \"\"\n"
        "    for (var i = 0; i < 3; i++)\n        out = out + call(a) + call(b) + \",\"\n"
        "    a.m = shadow\n    out = out + call(a) + call(b) + \",\"\n"
        "    var a2 = A()\n    out = out + call(a2) + \",\"\n"
        "    var t = {x: 1, y: 2}\n    out = out + toString(t.len()) + \",\"\n"
        "    var v = [1, 2, 3]\n    out = out + toString(v.len())\n"
        "    __dprint(out)\n}\nrun()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "A1B2,A1B2,A1B2,fieldB2,A1,2,3\n");
    }
}

// An integer key of a table read and written where it is (fusedGetIndexLocal(s), fusedSetIndexLocal):
// replaced and added keys, one far from the run and one below it, and the writes a __set takes (its
// class's, a field's) or a read of a key not there that a __get answers, each as the generic ops do
TEST_F(LoopShapes, AnIntegerKeyOfATableIsReadAndWrittenWhereItIs)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "import \"string\"\n"
        "class W\n{\n    init()\n    {\n        this.log = \"\"\n    }\n\n"
        "    __set(name, value)\n    {\n        this.log = this.log + toString(name) + \"=\" + toString(value) + \";\"\n        return value\n    }\n\n"
        "    __get(name)\n    {\n        return \"got\" + toString(name)\n    }\n}\n"
        "fun hook(self, name, value)\n{\n    __dprint(\"hook \" + toString(name))\n    return value\n}\n"
        "fun run()\n{\n    var t = {}\n    for (var i = 0; i < 4; i++)\n        t[i] = i * 10\n"
        "    t[2] = \"two\"\n    t[100] = \"far\"\n    t[-1] = \"neg\"\n    var s = \"\"\n"
        "    for (var i = -1; i < 5; i++)\n        s = s + toString(t[i]) + \",\"\n    __dprint(s + toString(t[100]))\n"
        "    var w = W()\n    var k = 7\n    w[k] = 1\n    w[k] = 2\n    __dprint(w.log)\n    __dprint(w[k])\n"
        "    var h = {a: 1}\n    h.__set = hook\n    var j = 3\n    h[j] = 9\n    __dprint(h[j])\n"
        "    var big = {}\n    for (var i = 0; i < 1000; i++)\n        big[i] = toString(i)\n"
        "    for (var i = 0; i < 1000; i++)\n        big[i] = big[i] + \"!\"\n    __dprint(big[999])\n}\nrun()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "neg,0,10,two,30,none,far\n7=1;7=2;\ngot7\nhook 3\nnone\n999!\n");
    }
}

// A function without upvalues has one closure (ObjFunction::sharedClosure): two made by one
// `fun` expression are the same value. A call learns it (CallCache) and calls it again from there;
// a site called with other functions, or whose global is given another function (a lambda, one with
// an upvalue), calls each. A return that frees a value of its frame (a table, a string) or closes an
// upvalue takes the full return
TEST_F(LoopShapes, ACallKnowsTheFunctionItCalledLastTime)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "import \"string\"\n"
        "fun fib(n)\n{\n    if (n < 2)\n        return n\n    return fib(n - 1) + fib(n - 2)\n}\n"
        "fun one(x)\n{\n    return x + 1\n}\n"
        "fun two(x)\n{\n    return x * 2\n}\n"
        "fun g(x)\n{\n    return \"g\"\n}\n"
        "fun callG()\n{\n    return g(0)\n}\n"
        "fun mk()\n{\n    return fun(x) { return x }\n}\n"
        "fun tables()\n{\n    var t = {a: 1}\n    var u = {b: 2}\n    var s = \"long text \" + toString(u.b)\n"
        "    return toString(t.a) + s\n}\n"
        "fun counter()\n{\n    var n = 0\n    return fun() { n = n + 1; return n }\n}\n"
        "fun run()\n{\n    __dprint(fib(15))\n    var fs = [one, two, one, two]\n    var r = \"\"\n"
        "    for (var f : fs)\n        r = r + toString(f(5)) + \",\"\n    __dprint(r)\n"
        "    var before = callG()\n    g = fun(x) { return \"lambda\" }\n    var after = callG()\n"
        "    var k = 7\n    g = fun(x) { return \"k\" + toString(k) }\n"
        "    __dprint(before + \",\" + after + \",\" + callG())\n"
        "    __dprint(mk() == mk())\n    __dprint(tables())\n    var c = counter()\n    c()\n    __dprint(c())\n}\nrun()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "610\n6,10,6,10,\ng,lambda,k7\ntrue\n1long text 2\n2\n");
    }
}

// A table past the shapes' depth keeps a dictionary of its own (ObjInstance::Dictionary, open
// addressing): heap and inline keys read, replaced and missed, a walk over every key, a __set field
// added to it seen by the writes after, a literal writing a key twice, a deep copy
TEST_F(LoopShapes, ATableOfManyStringKeysFindsEachInItsDictionary)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "import \"string\"\nimport \"algorithm\"\n"
        "fun hook(self, name, value)\n{\n    __dprint(\"hook \" + toString(name))\n    return value\n}\n"
        "fun run()\n{\n    var t = {}\n    for (var i = 0; i < 300; i++)\n        t[\"key number \" + toString(i)] = i\n"
        "    var sum = 0\n    for (var i = 0; i < 300; i++)\n        sum = sum + t[\"key number \" + toString(i)]\n"
        "    __dprint(sum)\n    __dprint(t[\"missing key here\"])\n    __dprint(t[\"k\"])\n"
        "    t[\"key number 7\"] = \"seven\"\n    __dprint(t[\"key number 7\"])\n"
        "    var n = 0\n    for (var k : t)\n        n = n + 1\n    __dprint(n)\n"
        "    t.small = 1\n    __dprint(t.small)\n"
        "    t.__set = hook\n    t[\"after hook\"] = 5\n    t[\"key number 8\"] = 6\n    __dprint(t[\"key number 8\"])\n"
        "    var lit = {a: 1, b: 2, a: 3}\n    __dprint(lit.a)\n"
        "    var copy = deepCopy(t)\n    __dprint(copy[\"key number 299\"])\n"
        "    var e = {}\n    for (var i = 0; i < 120; i++)\n        e[\"x\" + toString(i)] = i\n"
        "    __dprint(e.x0 + e.x119)\n    var s = 0\n    for (var i = 0; i < 120; i++)\n        s = s + e[\"x\" + toString(i)]\n"
        "    __dprint(s)\n}\nrun()\n";

    for (const bool fusion : {true, false})
    {
        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::OK);
        EXPECT_EQ(output, "44850\nnone\nnone\nseven\n300\n1\nhook after hook\nhook key number 8\n8\n3\n299\n119\n7140\n");
    }
}

// `v.push(x)` of a local list, a statement: the value, then one OP_List_Push. No read of the
// global `__push`, no call, no result popped
TEST_F(LoopShapes, AListPushIsNoCall)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    for (var k = 0; k < 10; k++)\n"
        "        v.push(k)\n"
        "    __dprint(v.len())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "10\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(output, "10\n");

    // f() alone: the len is answered where its list stands (FUSED_Len)
    EXPECT_EQ(runs(counts, "OP_Call"), 1u);
    EXPECT_EQ(listPushes(counts), 10u);
}

TEST_F(LoopShapes, AListPushTakesAnyValue)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var res = []\n"
        "    var arr = [1, 2, 3]\n"
        "    var v = [7, 8, 9]\n"
        "    var w = []\n"
        "    var s = 0\n"
        "    for (var j = 0; j < 3; j++)\n"
        "    {\n"
        "        res.push([])\n"
        "        var newArr = []\n"
        "        newArr.push(arr[j])\n"
        "        w.push(v.pop())\n"
        "        s = s + newArr[0] * 10 + res[j].len()\n"
        "    }\n"
        "    __dprint(res.len())\n"
        "    __dprint(s)\n"
        "    __dprint(w[0])\n"
        "    __dprint(w[2])\n"
        "    __dprint(v.len())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "3\n60\n9\n7\n0\n");

    std::string output;
    const auto counts = run(source, output);

    // f() and the three pops: no push is a call
    EXPECT_EQ(runs(counts, "OP_Call"), 4u);
    EXPECT_EQ(listPushes(counts), 9u);
}

// The push into what is no list is the call it was: the native's own message, the push's line
TEST_F(LoopShapes, APushIntoANonListFailsAsToday)
{
    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = 5\n"
        "    v.push(1)\n"
        "}\n"
        "f()\n";

    for (const bool fusion : {true, false})
    {
        const std::string message = errorOf(source, fusion);
        EXPECT_NE(message.find("push expects first argument to be an array"), std::string::npos) << message;
        EXPECT_NE(message.find("[line 4] in f\n"), std::string::npos) << message;
    }
}

// A script that writes `__push` has its own function called, its result dropped
TEST_F(LoopShapes, AReassignedPushIsCalled)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun mine(a, b)\n"
        "{\n"
        "    __dprint(\"mine\")\n"
        "}\n"
        "__push = mine\n"
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    v.push(1)\n"
        "    v.push(2)\n"
        "    var after = 7\n"
        "    __dprint(after)\n"
        "    __dprint(v.len())\n"
        "}\n"
        "f()\n";

    std::string output;
    const auto counts = run(source, output);

    // A result left on the stack would stand where `after` is read
    EXPECT_EQ(output, "mine\nmine\n7\n0\n");
    EXPECT_EQ(listPushes(counts), 2u);
}

// A closure that names the list could change it while the value is worked out: the call stays
TEST_F(LoopShapes, APushIntoACapturedLocalKeepsTheCall)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    v.push(1)\n"
        "    var g = fun() { return v.len() }\n"
        "    v.push(2)\n"
        "    __dprint(g())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "2\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 0u);

    // The closure called by the value: the push goes into the list v held before
    const std::string reassigned =
        "fun f()\n"
        "{\n"
        "    var v = [1]\n"
        "    var old = v\n"
        "    var reset = fun() { v = []\n return 2 }\n"
        "    v.push(reset())\n"
        "    __dprint(v.len())\n"
        "    __dprint(old.len())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(reassigned, "0\n2\n");
    EXPECT_EQ(listPushes(run(reassigned, output)), 0u);

    // A function statement in an if of f, which assigns v
    const std::string declared =
        "fun f(c)\n"
        "{\n"
        "    var v = [1]\n"
        "    var old = v\n"
        "    var r = none\n"
        "    if (c)\n"
        "    {\n"
        "        fun reset() { v = []\n return 2 }\n"
        "        r = reset\n"
        "    }\n"
        "    v.push(r())\n"
        "    __dprint(v.len())\n"
        "    __dprint(old.len())\n"
        "}\n"
        "f(true)\n";

    expectPrintsAtEveryLevel(declared, "0\n2\n");
    EXPECT_EQ(listPushes(run(declared, output)), 0u);

    // A local class whose method assigns v
    const std::string method =
        "fun f()\n"
        "{\n"
        "    var v = [1]\n"
        "    var old = v\n"
        "    class C\n"
        "    {\n"
        "        reset() { v = []\n return 5 }\n"
        "    }\n"
        "    var c = C()\n"
        "    v.push(c.reset())\n"
        "    __dprint(v.len())\n"
        "    __dprint(old.len())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(method, "0\n2\n");
    EXPECT_EQ(listPushes(run(method, output)), 0u);
}

// The fast path needs the push native to be marked as appending
TEST_F(LoopShapes, ThePushNativeIsMarkedAsAppending)
{
    MockLogger<TerminalSink> logger;

    EntitySystem ecs;
    VM vm;
    ecs.setupVm(vm);

    ASSERT_TRUE(IS_NAT_FUNC(vm.globalCells[vm.listPushSlot]));
    EXPECT_TRUE(vm.asNativeFunc(vm.globalCells[vm.listPushSlot])->appends);
}

// The list is read before the value: a value that assigns it pushes into the list it held
TEST_F(LoopShapes, AValueThatAssignsTheListKeepsTheCall)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = [1]\n"
        "    var old = v\n"
        "    v.push(v = [9])\n"
        "    __dprint(v.len())\n"
        "    __dprint(old.len())\n"
        "    __dprint(old[1][0])\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "1\n2\n9\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 0u);
}

// `__push(v, x)` written by hand, not by ListMethodsPass: the call it is, at every level
TEST_F(LoopShapes, AHandWrittenPushKeepsTheCall)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    __push(v, 1)\n"
        "    __push(v, 2)\n"
        "    __dprint(v.len())\n"
        "    __dprint(v[1])\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "2\n2\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 0u);
}

TEST_F(LoopShapes, PushAsAnExpressionKeepsTheCall)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    var w = v.push(1)\n"
        "    __dprint(w.len())\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "1\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 0u);
}

// The push last in a loop's body, which the loop passes move the test after
TEST_F(LoopShapes, AListPushAtTheEndOfALoopBody)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    var s = 0\n"
        "    for (var i = 0; i < 7; i++)\n"
        "    {\n"
        "        s = s + i\n"
        "        v.push(i)\n"
        "    }\n"
        "    var n = 0\n"
        "    while (n < 5)\n"
        "    {\n"
        "        n = n + 1\n"
        "        v.push(n)\n"
        "    }\n"
        "    __dprint(v.len())\n"
        "    __dprint(s)\n"
        "    __dprint(v[11])\n"
        "}\n"
        "f()\n";

    expectPrintsAtEveryLevel(source, "12\n21\n5\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 12u);
}

// A local read by its pushes alone, then returned: no pass takes its stores for unread
TEST_F(LoopShapes, AListOnlyPushedIntoIsStillFilled)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun fill(n)\n"
        "{\n"
        "    var v = []\n"
        "    for (var k = 0; k < n; k++)\n"
        "        v.push(k * 2)\n"
        "    v.push(n)\n"
        "    return v\n"
        "}\n"
        "var r = fill(4)\n"
        "__dprint(r.len())\n"
        "__dprint(r[3])\n"
        "__dprint(r[4])\n";

    expectPrintsAtEveryLevel(source, "5\n6\n4\n");

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(listPushes(counts), 5u);
}

// The value stops the script: its error and line, as without the opcode
TEST_F(LoopShapes, AValueThatFailsAppendsNothing)
{
    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    __dprint(v.len())\n"
        "    v.push(undefinedName)\n"
        "}\n"
        "f()\n";

    for (const bool fusion : {true, false})
    {
        // The message, then where it stopped: two messages
        auto sink = Logger::registerSink<AllMessagesSink>();

        std::string output;
        EXPECT_EQ(runScript(source, fusion, output), InterpretResult::RUNTIME_ERROR);

        const std::string text = std::static_pointer_cast<AllMessagesSink>(sink)->text;
        Logger::removeSink(sink);

        EXPECT_EQ(output, "0\n");
        EXPECT_NE(text.find("Undefined global variable 'undefinedName'.\n[line 5] in f\n"), std::string::npos) << text;
    }
}

// A for-in over the list pushed into: the walk goes as it went at O0
TEST_F(LoopShapes, APushIntoTheWalkedListKeepsTheWalk)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = [1, 2, 3, 4]\n"
        "    var seen = 0\n"
        "    for (var x : v)\n"
        "    {\n"
        "        seen = seen + 1\n"
        "        if (x < 3)\n"
        "            v.push(x + 10)\n"
        "    }\n"
        "    __dprint(seen)\n"
        "    __dprint(v.len())\n"
        "    __dprint(v[5])\n"
        "}\n"
        "f()\n";

    const std::string atO0 = printedAt(source, VmOptimizationLevel::O0);

    EXPECT_EQ(printedAt(source, VmOptimizationLevel::O2), atO0);
    EXPECT_EQ(printedAt(source, VmOptimizationLevel::O3), atO0);

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(output, atO0);
    EXPECT_GT(listPushes(counts), 0u);
}

// `v.push(k)`, k a local: its read and the push in one dispatch
TEST_F(LoopShapes, AListPushOfALocalIsOneInstruction)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    for (var k = 0; k < 10; k++)\n"
        "        v.push(k)\n"
        "    __dprint(v.len())\n"
        "    __dprint(v[9])\n"
        "}\n"
        "f()\n";

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(output, "10\n9\n");
    EXPECT_EQ(runs(counts, "FUSED_ListPush(L)"), 10u);
    EXPECT_EQ(runs(counts, "OP_List_Push"), 0u);
}

TEST_F(LoopShapes, AListPushOfAnIndexIsNotFused)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun f()\n"
        "{\n"
        "    var arr = [4, 5, 6]\n"
        "    var v = []\n"
        "    for (var j = 0; j < 3; j++)\n"
        "        v.push(arr[j])\n"
        "    __dprint(v[2])\n"
        "}\n"
        "f()\n";

    std::string output;
    const auto counts = run(source, output);

    EXPECT_EQ(output, "6\n");
    EXPECT_EQ(runs(counts, "FUSED_ListPush(L)"), 0u);
    EXPECT_GT(runs(counts, "OP_List_Push"), 0u);
}

// The permutations of the plan's worked example: the same with the decoder's fusion and without
TEST_F(LoopShapes, AListPushFusedOrNotPrintsTheSame)
{
    MockLogger<TerminalSink> logger;

    const std::string source =
        "fun permutations(arr)\n"
        "{\n"
        "    var res = []\n"
        "    if (arr.len() == 0)\n"
        "    {\n"
        "        res.push([])\n"
        "        return res\n"
        "    }\n"
        "    for (var i = 0; i < arr.len(); i++)\n"
        "    {\n"
        "        var rest = []\n"
        "        for (var j = 0; j < arr.len(); j++)\n"
        "        {\n"
        "            if (j != i)\n"
        "                rest.push(arr[j])\n"
        "        }\n"
        "        for (var p : permutations(rest))\n"
        "        {\n"
        "            var perm = [arr[i]]\n"
        "            for (var k : p)\n"
        "            {\n"
        "                perm.push(k)\n"
        "            }\n"
        "            res.push(perm)\n"
        "        }\n"
        "    }\n"
        "    return res\n"
        "}\n"
        "__dprint(permutations([1, 2, 3, 4]).len())\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(source, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(source, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, "24\n");
    EXPECT_EQ(plain, fused);

    // The value's last read fused with the push, which the `and`'s jump lands on alone; the list
    // pushed into itself
    const std::string branches =
        "fun f(c)\n"
        "{\n"
        "    var v = []\n"
        "    var a = 1\n"
        "    var k = 2\n"
        "    for (var i = 0; i < 3; i++)\n"
        "        v.push(c and a or k)\n"
        "    v.push(v)\n"
        "    __dprint(v[0])\n"
        "    __dprint(v[3].len())\n"
        "}\n"
        "f(true)\n"
        "f(false)\n";

    EXPECT_EQ(runScript(branches, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(branches, false, plain), InterpretResult::OK);

    EXPECT_EQ(fused, "1\n4\n2\n4\n");
    EXPECT_EQ(plain, fused);
    expectPrintsAtEveryLevel(branches, fused);

    // f(true) reaches each push in the loop by the jump, f(false) by the fused read
    std::string output;
    const auto counts = run(branches, output);
    EXPECT_EQ(runs(counts, "FUSED_ListPush(L)"), 5u);
    EXPECT_EQ(runs(counts, "OP_List_Push"), 3u);
}

// A local pushed where the push cannot append: the call it was, fused or not
TEST_F(LoopShapes, AListPushOfALocalThatCannotAppendIsTheCall)
{
    MockLogger<TerminalSink> logger;

    const std::string notAList =
        "fun f()\n"
        "{\n"
        "    var v = 5\n"
        "    var k = 1\n"
        "    v.push(k)\n"
        "}\n"
        "f()\n";

    for (const bool fusion : {true, false})
    {
        const std::string message = errorOf(notAList, fusion);
        EXPECT_NE(message.find("push expects first argument to be an array"), std::string::npos) << message;
        EXPECT_NE(message.find("[line 5] in f\n"), std::string::npos) << message;
    }

    // The value on a line of its own: the error is on the push's line, not the value's
    const std::string valueOnItsLine =
        "fun f()\n"
        "{\n"
        "    var v = 5\n"
        "    var k = 1\n"
        "    v.push(\n"
        "        k\n"
        "    )\n"
        "}\n"
        "f()\n";

    for (const bool fusion : {true, false})
    {
        const std::string message = errorOf(valueOnItsLine, fusion);
        EXPECT_NE(message.find("push expects first argument to be an array"), std::string::npos) << message;
        EXPECT_NE(message.find("[line 7] in f\n"), std::string::npos) << message;
    }

    const std::string reassigned =
        "fun mine(a, b)\n"
        "{\n"
        "    __dprint(b)\n"
        "}\n"
        "__push = mine\n"
        "fun f()\n"
        "{\n"
        "    var v = []\n"
        "    var k = 3\n"
        "    v.push(k)\n"
        "    v.push(k)\n"
        "    var after = 7\n"
        "    __dprint(after)\n"
        "    __dprint(v.len())\n"
        "}\n"
        "f()\n";

    std::string fused, plain;
    EXPECT_EQ(runScript(reassigned, true, fused), InterpretResult::OK);
    EXPECT_EQ(runScript(reassigned, false, plain), InterpretResult::OK);

    // A result left on the stack would stand where `after` is read
    EXPECT_EQ(fused, "3\n3\n7\n0\n");
    EXPECT_EQ(plain, fused);

    std::string output;
    EXPECT_EQ(runs(run(reassigned, output), "FUSED_ListPush(L)"), 2u);
    EXPECT_EQ(output, fused);
}

} // namespace test
} // namespace pg
