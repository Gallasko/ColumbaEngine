#include "gtest/gtest.h"

#include "Compiler/ast/analysis/locations.h"
#include "Compiler/ast/analysis/ssa.h"
#include "Compiler/ast/analysis/summaries.h"
#include "Compiler/ast/pass/ast_analysis.h"
#include "Compiler/ast/pass/effects.h"
#include "Compiler/ast/pass/list_methods.h"
#include "Compiler/ast/pass/program_consts.h"
#include "Compiler/vm.h"
#include "ECS/entitysystem.h"

#include "Interpreter/lexer.h"
#include "Interpreter/parser.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>

namespace pg
{
    namespace test
    {
        using namespace ast::analysis;
        using ast::StatementEffects;

        TEST(EffectLocations, PathsInternAndOverlap)
        {
            Locations l;
            const LocId a = l.global("a");
            const LocId ax = l.child(a, l.key("x")), axs = l.child(ax, Locations::AnyKey);
            EXPECT_EQ(l.text(axs), "g:a.x.*");
            EXPECT_EQ(l.child(a, l.key("x")), ax);  // interned
            const LocId amountAny = l.child(l.child(l.child(a, Locations::AnyKey), l.key("gains")), l.key("amount"));
            const LocId amountGains = l.child(l.child(l.child(a, l.key("gains")), l.key("gains")), l.key("amount"));
            EXPECT_TRUE(l.overlaps(amountAny, amountGains));
            EXPECT_FALSE(l.overlaps(ax, l.child(a, l.key("y"))));
            EXPECT_TRUE(l.overlaps(a, axs));  // a prefix overlaps below it
            EXPECT_TRUE(l.within(l.child(ax, l.key("y")), l.child(a, Locations::AnyKey)));
            EXPECT_FALSE(l.within(l.child(a, Locations::AnyKey), ax));
            EXPECT_FALSE(l.overlaps(ax, l.child(l.global("b"), l.key("x"))));
            LocId deepest = a;
            for (int i = 0; i < 8; ++i) deepest = l.child(deepest, l.key("k"));
            EXPECT_EQ(l.depth(deepest), MaxDepth);
            EXPECT_TRUE(l.deep(deepest));
            EXPECT_EQ(l.child(deepest, l.key("z")), deepest);
            EXPECT_EQ(l.text(l.child(l.param(0), l.paramKey(1))), "#0.[#1]");
            EXPECT_TRUE(l.overlaps(l.unknown(), ax));
        }

        TEST(EffectLocations, RootsAndText)
        {
            Locations l;
            int s1, s2;
            EXPECT_EQ(l.text(l.input("cfg")), "in:cfg");
            EXPECT_EQ(l.text(l.site(&s1)), "@0");
            EXPECT_EQ(l.text(l.site(&s2)), "@1");
            EXPECT_EQ(l.site(&s1), l.site(&s1));
            EXPECT_EQ(l.text(l.unknown()), "?");
            EXPECT_EQ(l.rootKind(l.param(2)), RootKind::Param);
            EXPECT_NE(l.global("a"), l.input("a"));
            const LocId p = l.child(l.child(l.child(l.param(0), l.paramKey(1)), Locations::AnyKey), l.key("amount"));
            EXPECT_EQ(l.text(p), "#0.[#1].*.amount");
            EXPECT_TRUE(l.isParamKey(l.keyOf(l.parent(l.parent(p)))));
            EXPECT_EQ(l.paramOfKey(l.keyOf(l.parent(l.parent(p)))), 1u);
            EXPECT_EQ(l.rootOf(p), l.param(0));
            EXPECT_TRUE(l.within(p, l.param(0)));
            EXPECT_FALSE(l.within(p, l.unknown()));
            EXPECT_FALSE(l.within(l.unknown(), l.unknown()));
        }

        TEST(EffectLocations, DeepFromCreationAndSeededAnyKey)
        {
            Locations l;
            LocId n = l.global("a");
            for (int i = 0; i < MaxDepth - 1; ++i) n = l.child(n, l.key("k"));
            EXPECT_FALSE(l.deep(n));
            n = l.child(n, l.key("k"));
            EXPECT_TRUE(l.deep(n));  // deep before any child is asked of it
            Locations fresh;
            EXPECT_EQ(fresh.text(fresh.child(fresh.param(0), Locations::AnyKey)), "#0.*");
        }

        namespace
        {
            // The top-level statements of a source
            std::vector<StatementPtr> parsed(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                std::vector<StatementPtr> out;

                while (not statements.empty())
                {
                    if (statements.front())
                        out.push_back(statements.front());

                    statements.pop();
                }

                return out;
            }

            // The IR of the source's first function; a name the source does not define is a native
            BodyIR firstFunction(const std::string& source, Locations& locs)
            {
                auto statements = parsed(source);
                std::set<std::string> defined;

                for (const auto& s : statements)
                {
                    if (s->kind() == AstKind::FunctionStatement)
                        defined.insert(std::static_pointer_cast<FunctionStatement>(s)->name.text);
                }

                for (const auto& s : statements)
                {
                    if (s->kind() == AstKind::FunctionStatement)
                        return buildFunction(*std::static_pointer_cast<FunctionStatement>(s), locs, [&](const std::string& n) { return defined.count(n) == 0; }, NativeFacts(nullptr));
                }

                ADD_FAILURE() << "no function in the source";
                return {};
            }

            // The ops and names of the leaves of a value, in order
            std::vector<std::string> leafTexts(const BodyIR& ir, ValueId v)
            {
                std::vector<std::string> out;

                for (auto l : ir.leaves(v))
                {
                    const Node& n = ir.nodes[l];

                    switch (n.op)
                    {
                        case Op::Const: out.push_back("const " + n.name); break;
                        case Op::Pure: out.push_back("pure"); break;
                        case Op::Field: out.push_back("field"); break;
                        case Op::Param: out.push_back("param"); break;
                        case Op::Literal: out.push_back("literal"); break;
                        case Op::Call: out.push_back("call " + n.name); break;
                        case Op::Unknown: out.push_back("unknown"); break;
                        case Op::Global: out.push_back("global " + n.name); break;
                        default: out.push_back("other"); break;
                    }
                }

                return out;
            }
        }

        TEST(EffectSsa, LookupIsAPhiOfTheFieldAndTheDefault)
        {
            Locations locs;
            auto ir = firstFunction("fun f(t, k)\n{\n    var l = lookup(t, k, [])\n    return l\n}\n", locs);
            EXPECT_EQ(ir.dump(), "%0 = param 0\n%1 = param 1\n%2 = field %0 [#1]\n%3 = literal @0\n%4 = phi %2 %3\nreturn %4\n");
        }

        TEST(EffectSsa, AnIfMergesItsBranches)
        {
            Locations locs;
            auto ir = firstFunction("fun g(c)\n{\n    var x = 1\n    if (c)\n    {\n        x = 2\n    }\n    return x\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 1", "const 2"}));
        }

        TEST(EffectSsa, ABreakReachesAfterTheLoop)
        {
            Locations locs;
            auto ir = firstFunction(
                "fun h(n)\n{\n    var x = 0\n    while (x < n)\n    {\n        if (x > 5)\n        {\n            x = 9\n            break\n        }\n"
                "        x = x + 1\n    }\n    return x\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 0", "const 9", "pure"}));
        }

        TEST(EffectSsa, AContinueFeedsTheHeader)
        {
            Locations locs;
            auto ir = firstFunction(
                "fun c(n)\n{\n    var x = 0\n    for (var i = 0; i < n; i++)\n    {\n        if (i == 2)\n        {\n            x = 7\n            continue\n        }\n"
                "        x = 1\n    }\n    return x\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 0", "const 7", "const 1"}));
        }

        TEST(EffectSsa, ALocalTableFieldIsTheValueWritten)
        {
            Locations locs;
            auto ir = firstFunction("fun t()\n{\n    var t = {x: 1}\n    t.x = 2\n    return t.x\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 2"}));
            ASSERT_EQ(ir.stores.size(), 1u);
            EXPECT_EQ(ir.stores[0].key, locs.key("x"));
            EXPECT_EQ(ir.nodes[ir.stores[0].base].op, Op::Literal);
            EXPECT_EQ(ir.nodes[ir.stores[0].value].name, "2");
        }

        TEST(EffectSsa, AClosureIsASiteThatCapturesWhatItReads)
        {
            Locations locs;
            auto ir = firstFunction("fun m(t)\n{\n    var g = fun()\n    {\n        t.x = 1\n    }\n    return 0\n}\n", locs);
            EXPECT_FALSE(ir.unknown);

            ASSERT_EQ(ir.closures.size(), 1u);
            const MadeClosure& c = ir.closures[0];
            EXPECT_EQ(locs.siteKind(c.site), SiteKind::Closure);
            EXPECT_EQ(c.arity, 0u);
            ASSERT_EQ(c.captures.size(), 1u);
            EXPECT_EQ(c.captures[0].name, "t");
            ASSERT_LT(c.captures[0].outer, ir.nodes.size());
            EXPECT_EQ(ir.nodes[c.captures[0].outer].op, Op::Param);
        }

        TEST(EffectSsa, ALoopOverATableGivesItsEntries)
        {
            Locations locs;
            auto ir = firstFunction("fun e(t)\n{\n    for (var v : t)\n    {\n        push(v, 1)\n    }\n}\n", locs);
            ASSERT_EQ(ir.stores.size(), 1u);
            const Node& base = ir.nodes[ir.stores[0].base];
            EXPECT_EQ(base.op, Op::Field);
            EXPECT_EQ(base.key, Locations::AnyKey);
            EXPECT_EQ(base.in, (std::vector<ValueId>{0}));
            EXPECT_EQ(ir.stores[0].key, Locations::AnyKey);
            EXPECT_FALSE(ir.unknown);
        }

        TEST(EffectSsa, ATableHandedAwayIsReadFromItsField)
        {
            // Handed to a call, the table may be written: its field is read again, not remembered
            Locations locs;
            auto ir = firstFunction("fun a()\n{\n    var t = {x: 1}\n    t.x = 2\n    touch(t)\n    return t.x\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"field"}));
        }

        TEST(EffectSsa, ALoopSeesWhatItsLaterCallWrote)
        {
            // The read comes first in the body, but the call of the turn before may have written it
            Locations locs;
            auto ir = firstFunction(
                "fun l(n)\n{\n    var t = {x: 1}\n    var y = 0\n    while (y < n)\n    {\n        y = t.x\n        touch(t)\n    }\n    return y\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 0", "field"}));
        }

        TEST(EffectSsa, AGlobalAssignedIsARebind)
        {
            Locations locs;
            auto ir = firstFunction("fun w()\n{\n    lastAge = 4\n    count++\n}\n", locs);
            ASSERT_EQ(ir.rebinds.size(), 2u);
            EXPECT_EQ(ir.rebinds[0].first, "lastAge");
            EXPECT_EQ(ir.nodes[ir.rebinds[0].second].name, "4");
            EXPECT_EQ(ir.rebinds[1].first, "count");
            EXPECT_EQ(ir.nodes[ir.rebinds[1].second].op, Op::Pure);
        }

        TEST(EffectSsa, CallsOfNativesFunctionsAndValues)
        {
            auto statements = parsed("fun k(o, f)\n{\n    var n = len(o)\n    helper(o)\n    o.m(n)\n    f(2)\n}\n");
            ASSERT_EQ(statements.size(), 1u);
            Locations locs;
            auto kir = buildFunction(*std::static_pointer_cast<FunctionStatement>(statements[0]), locs, [](const std::string& n) { return n != "helper"; }, NativeFacts(nullptr));

            std::vector<const Node*> calls;
            const Node* native = nullptr;

            for (const auto& n : kir.nodes)
            {
                if (n.op == Op::Call)
                    calls.push_back(&n);
                else if (n.op == Op::Native)
                    native = &n;
            }

            ASSERT_NE(native, nullptr);
            EXPECT_EQ(native->name, "len");
            EXPECT_EQ(NativeFacts(nullptr).kindOf("len"), NativeKind::Fresh);
            EXPECT_EQ(NativeFacts(nullptr).kindOf("helper"), NativeKind::None);

            ASSERT_EQ(calls.size(), 3u);
            EXPECT_EQ(calls[0]->name, "helper");
            EXPECT_EQ(calls[0]->in, (std::vector<ValueId>{0}));

            // A method: no name, its receiver handed with its arguments
            EXPECT_EQ(calls[1]->name, "");
            EXPECT_NE(std::find(calls[1]->in.begin(), calls[1]->in.end(), 0u), calls[1]->in.end());
            EXPECT_NE(calls[1]->origin, nullptr);

            // A local called: no name
            EXPECT_EQ(calls[2]->name, "");
        }

        TEST(EffectSsa, TopLevelDefinesAndRebinds)
        {
            Locations locs;
            auto statements = parsed("var a = make()\nb = 3\n{\n    var c = 1\n    c = 2\n}\n");
            ASSERT_EQ(statements.size(), 3u);
            auto native = [](const std::string&) { return true; };

            auto defined = buildTopLevel(statements[0], locs, native, NativeFacts(nullptr));
            ASSERT_EQ(defined.defines.size(), 1u);
            EXPECT_EQ(defined.defines[0].first, "a");
            EXPECT_EQ(defined.nodes[defined.defines[0].second].op, Op::Call);
            EXPECT_TRUE(defined.rebinds.empty());

            auto rebound = buildTopLevel(statements[1], locs, native, NativeFacts(nullptr));
            ASSERT_EQ(rebound.rebinds.size(), 1u);
            EXPECT_EQ(rebound.rebinds[0].first, "b");

            // A var of a block is a local, even at the top level
            auto block = buildTopLevel(statements[2], locs, native, NativeFacts(nullptr));
            EXPECT_TRUE(block.defines.empty());
            EXPECT_TRUE(block.rebinds.empty());
        }

        TEST(EffectSsa, ANestedFunIsAClosure)
        {
            Locations locs;
            auto ir = firstFunction("fun n()\n{\n    fun inner()\n    {\n        return 1\n    }\n    return inner()\n}\n", locs);
            EXPECT_FALSE(ir.unknown);
            ASSERT_EQ(ir.closures.size(), 1u);
            // The nested fun is a local: calling it names no global
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(ir.nodes[ir.returns[0]].op, Op::Call);
            EXPECT_EQ(ir.nodes[ir.returns[0]].name, "");
        }
        TEST(EffectSsa, ThisIsUnknown)
        {
            Locations locs;
            auto ir = firstFunction("fun s()\n{\n    var a = this\n    return a\n}\n", locs);
            EXPECT_TRUE(ir.unknown);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(ir.nodes[ir.returns[0]].op, Op::Unknown);
        }

        TEST(EffectSsa, TheDefaultOfALookupRunsBeforeItsField)
        {
            // touch(t) runs before the field is read and may set t.x: the field is not the 1 of the literal
            Locations locs;
            auto ir = firstFunction("fun f()\n{\n    var t = {x: 1}\n    var v = lookup(t, \"x\", touch(t))\n    return v\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"call touch", "field"}));
        }

        TEST(EffectSsa, ANameBoundOnOneSideIsUnknownOnTheOther)
        {
            // `if (c) var x = 1` without a block: the parser takes no var there, so it is grafted
            auto statements = parsed("fun g(c)\n{\n    if (c)\n    {\n        c = 1\n    }\n    return x\n}\n");
            auto bare = parsed("var x = 1\n");
            ASSERT_EQ(statements.size(), 1u);
            ASSERT_EQ(bare.size(), 1u);

            auto f = std::static_pointer_cast<FunctionStatement>(statements[0]);
            auto body = std::static_pointer_cast<BlockStatement>(f->body);
            ASSERT_EQ(body->statements.front()->kind(), AstKind::IfStatement);
            std::static_pointer_cast<IfStatement>(body->statements.front())->thenBranch = bare[0];

            Locations locs;
            auto ir = buildFunction(*f, locs, [](const std::string&) { return true; }, NativeFacts(nullptr));
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 1", "unknown"}));
        }

        TEST(EffectSsa, AnAssignmentInsideAndReachesTheJoin)
        {
            Locations locs;
            auto ir = firstFunction("fun a(c)\n{\n    var z = 0\n    var w = c or (z = 5)\n    return z\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 0", "const 5"}));
        }

        TEST(EffectSsa, AnInnerLoopsBreakFeedsTheOuterHeader)
        {
            Locations locs;
            auto ir = firstFunction(
                "fun n(a)\n{\n    var y = 0\n    var i = 0\n    while (i < a)\n    {\n        while (true)\n        {\n            y = 3\n            break\n        }\n"
                "        i = i + 1\n    }\n    return y\n}\n", locs);
            ASSERT_EQ(ir.returns.size(), 1u);

            // y after the outer loop is its header phi: what it was before, and what the inner break left
            const Node& header = ir.nodes[ir.returns[0]];
            EXPECT_EQ(header.op, Op::Phi);
            EXPECT_EQ(header.in.size(), 2u);
            EXPECT_EQ(leafTexts(ir, ir.returns[0]), (std::vector<std::string>{"const 0", "const 3"}));
        }

        TEST(EffectSsa, InsertAndMergeStore)
        {
            Locations locs;
            auto ir = firstFunction("fun i(l, v)\n{\n    insert(l, 0, v)\n    merge(l, v)\n}\n", locs);
            ASSERT_EQ(ir.stores.size(), 2u);
            EXPECT_EQ(ir.stores[0].base, 0u);
            EXPECT_EQ(ir.stores[0].key, Locations::AnyKey);
            EXPECT_EQ(ir.stores[0].value, 1u);

            // merge puts what its second holds in its first
            EXPECT_EQ(ir.stores[1].base, 0u);
            EXPECT_EQ(ir.stores[1].key, Locations::AnyKey);
            const Node& held = ir.nodes[ir.stores[1].value];
            EXPECT_EQ(held.op, Op::Field);
            EXPECT_EQ(held.key, Locations::AnyKey);
            EXPECT_EQ(held.in, (std::vector<ValueId>{1}));
        }

        TEST(EffectSsa, AChainedSetWritesTheFieldRead)
        {
            Locations locs;
            auto ir = firstFunction("fun s(a, v)\n{\n    a.b.c = v\n    a.b.c.d = v\n}\n", locs);
            ASSERT_EQ(ir.stores.size(), 2u);

            const Node& ab = ir.nodes[ir.stores[0].base];
            EXPECT_EQ(ab.op, Op::Field);
            EXPECT_EQ(ab.key, locs.key("b"));
            EXPECT_EQ(ab.in, (std::vector<ValueId>{0}));
            EXPECT_EQ(ir.stores[0].key, locs.key("c"));

            // a.b.c: a field of a field
            const Node& abc = ir.nodes[ir.stores[1].base];
            EXPECT_EQ(abc.op, Op::Field);
            EXPECT_EQ(abc.key, locs.key("c"));
            ASSERT_EQ(abc.in.size(), 1u);
            EXPECT_EQ(ir.nodes[abc.in[0]].op, Op::Field);
            EXPECT_EQ(ir.stores[1].key, locs.key("d"));
        }

        namespace
        {
            // Every function of a source summed up, each one followed; the statements live as long as the IR
            struct Summed
            {
                std::vector<StatementPtr> statements;
                Locations locs;
                std::map<std::string, BodyIR> bodies;
                std::map<std::string, Summary> summaries;
                size_t collapsed = 0;

                const Summary& of(const std::string& name) const { return summaries.at(name); }

                std::set<std::string> writeTexts(const std::string& name) const
                {
                    std::set<std::string> out;

                    for (const auto& w : of(name).writes)
                        out.insert(locs.text(w.at));

                    return out;
                }

                const Write* write(const std::string& name, const std::string& text) const
                {
                    for (const auto& w : of(name).writes)
                    {
                        if (locs.text(w.at) == text)
                            return &w;
                    }

                    return nullptr;
                }

                bool hasEdge(const std::string& name, const std::string& at, const std::string& value) const
                {
                    for (const auto& e : of(name).edges)
                    {
                        if (locs.text(e.at) == at and locs.text(e.value) == value)
                            return true;
                    }

                    return false;
                }
            };

            std::unique_ptr<Summed> summed(const std::string& source)
            {
                auto out = std::make_unique<Summed>();
                out->statements = parsed(source);
                std::map<std::string, int> defined;

                for (const auto& s : out->statements)
                {
                    if (s->kind() == AstKind::FunctionStatement)
                        ++defined[std::static_pointer_cast<FunctionStatement>(s)->name.text];
                }

                auto isNative = [&defined](const std::string& n) { return defined.count(n) == 0; };

                for (const auto& s : out->statements)
                {
                    if (s->kind() == AstKind::FunctionStatement)
                    {
                        auto f = std::static_pointer_cast<FunctionStatement>(s);
                        out->bodies[f->name.text] = buildFunction(*f, out->locs, isNative, NativeFacts(nullptr));
                    }
                }

                auto once = [&defined](const std::string& n) { auto it = defined.find(n); return it != defined.end() and it->second == 1; };
                auto isDefined = [&defined](const std::string& n) { return defined.count(n) > 0; };
                out->summaries = summarize(out->bodies, out->locs, once, isDefined, NativeFacts(nullptr), out->collapsed);
                return out;
            }

            const std::string amountsOfSource =
                "fun amountsOf(table, key)\n"
                "{\n"
                "    var list = lookup(table, key, [])\n"
                "\n"
                "    for (var i = 0; i < len(list); i++)\n"
                "    {\n"
                "        list[i].amount = lookup(list[i], \"amount\", 1)\n"
                "    }\n"
                "\n"
                "    return list\n"
                "}\n";
        }

        TEST(EffectSummaries, AmountsOfWritesTheAmountOfItsListEntriesIdempotently)
        {
            auto s = summed(amountsOfSource);
            const Summary& a = s->of("amountsOf");

            // The rows' entries, and the fresh default, which escapes through the return
            EXPECT_EQ(s->writeTexts("amountsOf"), (std::set<std::string>{"#0.[#1].*.amount", "@0.*.amount"}));

            for (const auto& w : a.writes)
            {
                EXPECT_TRUE(w.idempotence.shape) << s->locs.text(w.at);
                EXPECT_TRUE(w.idempotence.needsParams.empty()) << s->locs.text(w.at);
                EXPECT_TRUE(w.idempotence.needsGlobals.empty()) << s->locs.text(w.at);
            }

            std::set<std::string> returns;

            for (auto r : a.returns)
                returns.insert(s->locs.text(r));

            EXPECT_TRUE(returns.count("#0.[#1]"));
            EXPECT_TRUE(a.edges.empty());  // the amount written back is the one already there
            EXPECT_FALSE(a.unknown);
            EXPECT_EQ(a.arity, 2u);
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, ACounterIsNotIdempotent)
        {
            auto s = summed("fun bump(t)\n{\n    t.count = t.count + 1\n}\n");
            const Write* w = s->write("bump", "#0.count");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AFlagIsIdempotent)
        {
            auto s = summed("fun mark(t)\n{\n    t.done = true\n}\n");
            const Write* w = s->write("mark", "#0.done");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
            EXPECT_TRUE(w->idempotence.needsParams.empty());
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AParameterStoredNeedsItsArgument)
        {
            auto s = summed("fun put(t, v)\n{\n    t.x = v\n}\n");
            const Write* w = s->write("put", "#0.x");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
            EXPECT_EQ(w->idempotence.needsParams, (std::set<uint32_t>{1}));
            EXPECT_TRUE(s->hasEdge("put", "#0.x", "#1"));
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AGlobalStoredNeedsTheGlobal)
        {
            auto s = summed("fun put(t)\n{\n    t.x = level\n}\n");
            const Write* w = s->write("put", "#0.x");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
            EXPECT_EQ(w->idempotence.needsGlobals, (std::set<std::string>{"level"}));
            EXPECT_TRUE(s->of("put").reads.count("level"));
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSsa, AListSpecifierWritesItsList)
        {
            // [float] converts the list where it stands: a write of any entry of parameter 0
            Locations locs;
            auto ir = firstFunction("fun f(a: [float], n: int)\n{\n}\n", locs);
            ASSERT_EQ(ir.stores.size(), 1u);
            EXPECT_EQ(ir.stores[0].base, 0u);
            EXPECT_EQ(ir.stores[0].key, Locations::AnyKey);

            // A scalar specifier writes nothing
            Locations scalarLocs;
            EXPECT_TRUE(firstFunction("fun g(n: int, x: float)\n{\n}\n", scalarLocs).stores.empty());
        }

        TEST(EffectSummaries, AListSpecifierWritesItsParameter)
        {
            auto s = summed("fun f(a: [float])\n{\n}\n");
            const Summary& f = s->of("f");
            bool within = false;

            for (const auto& w : f.writes)
                within = within or s->locs.within(w.at, s->locs.param(0));

            EXPECT_TRUE(within);
        }

        TEST(EffectSsa, AListSpecifierWritesWhatIsAssignedOrReturned)
        {
            // Assigned to a typed local, the list given is converted where it stands
            Locations locs;
            auto assigned = firstFunction("fun f(a)\n{\n    var ys: [float] = [0.0]\n    ys = a\n}\n", locs);
            bool writesA = false;

            for (const auto& store : assigned.stores)
                writesA = writesA or (store.base == 0u and store.key == Locations::AnyKey);

            EXPECT_TRUE(writesA) << assigned.dump();

            // Returned by a function with a list return type, the same
            Locations returnLocs;
            auto returned = firstFunction("fun g(a): [float]\n{\n    return a\n}\n", returnLocs);
            ASSERT_EQ(returned.stores.size(), 1u) << returned.dump();
            EXPECT_EQ(returned.stores[0].base, 0u);
            EXPECT_EQ(returned.stores[0].key, Locations::AnyKey);
        }

        TEST(EffectSummaries, APushIsNotIdempotent)
        {
            auto s = summed("fun add(l, v)\n{\n    push(l, v)\n}\n");
            const Summary& a = s->of("add");
            ASSERT_FALSE(a.writes.empty());
            bool within = false;

            for (const auto& w : a.writes)
            {
                within = within or s->locs.within(w.at, s->locs.param(0));
                EXPECT_FALSE(w.idempotence.shape) << s->locs.text(w.at);
            }

            EXPECT_TRUE(within);
            EXPECT_TRUE(s->hasEdge("add", "#0.*", "#1"));
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, ACallSubstitutesTheKey)
        {
            auto s = summed("fun g(a)\n{\n    amountsOf(a, \"gains\")\n}\n\n" + amountsOfSource);
            EXPECT_TRUE(s->writeTexts("g").count("#0.gains.*.amount"));
            const Write* w = s->write("g", "#0.gains.*.amount");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
            EXPECT_FALSE(s->of("g").unknown);
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, RecursionConverges)
        {
            auto s = summed("fun walk(t)\n{\n    if (t.next)\n    {\n        walk(t.next)\n    }\n\n    t.seen = 1\n}\n");
            const Summary& w = s->of("walk");
            EXPECT_TRUE(s->writeTexts("walk").count("#0.seen"));
            const LocId next = s->locs.child(s->locs.param(0), s->locs.key("next"));
            bool below = false;

            for (const auto& write : w.writes)
                below = below or s->locs.within(write.at, next);

            EXPECT_TRUE(below);
            EXPECT_FALSE(w.unknown);
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AValueCalledIsUnknown)
        {
            auto s = summed("fun cb(f, t)\n{\n    f(t)\n}\n");
            EXPECT_TRUE(s->of("cb").unknown);
            const Write* w = s->write("cb", "#1.*");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AClosureNeverCalledDoesNothing)
        {
            auto s = summed("fun mk(t)\n{\n    var g = fun()\n    {\n        t.x = 1\n    }\n\n    return 0\n}\n");
            EXPECT_FALSE(s->of("mk").unknown);
            EXPECT_TRUE(s->writeTexts("mk").empty());
            EXPECT_EQ(s->collapsed, 0u);
        }

        TEST(EffectSummaries, AClosureThatEscapesIsUnknown)
        {
            // Returned, handed to a native that keeps it, stored: what calls it then is not known
            for (const std::string source : {"fun mk(t)\n{\n    return fun()\n    {\n        t.x = 1\n    }\n}\n",
                                             "fun mk(t)\n{\n    helper(fun()\n    {\n        t.x = 1\n    })\n}\n",
                                             "fun mk(t)\n{\n    t.f = fun()\n    {\n        return 1\n    }\n}\n",
                                             "fun mk(t)\n{\n    fun again()\n    {\n        again()\n    }\n    again()\n}\n"})
            {
                auto s = summed(source);
                EXPECT_TRUE(s->of("mk").unknown) << source;
                EXPECT_TRUE(s->writeTexts("mk").count("?")) << source;
            }
        }

        TEST(EffectSummaries, AnUnknownCallMayStoreOneOperandInAnother)
        {
            auto s = summed("fun h(a, b)\n{\n    helper(a, b)\n}\n");
            EXPECT_TRUE(s->of("h").unknown);
            EXPECT_TRUE(s->writeTexts("h").count("#0.*"));
            EXPECT_TRUE(s->writeTexts("h").count("#1.*"));
            EXPECT_TRUE(s->hasEdge("h", "#0.*", "#1"));
            EXPECT_TRUE(s->hasEdge("h", "#1.*", "#0.*"));
        }

        TEST(EffectSummaries, IdempotenceThroughACall)
        {
            // put's write needs its argument 1: a constant at one call, a counter at the other
            auto s = summed("fun put(t, v)\n{\n    t.x = v\n}\n\n"
                            "fun good(t)\n{\n    put(t, 3)\n}\n\n"
                            "fun bad(t)\n{\n    put(t, t.x + 1)\n}\n\n"
                            "fun passes(t, w)\n{\n    put(t, w)\n}\n");
            const Write* good = s->write("good", "#0.x");
            ASSERT_NE(good, nullptr);
            EXPECT_TRUE(good->idempotence.shape);
            const Write* bad = s->write("bad", "#0.x");
            ASSERT_NE(bad, nullptr);
            EXPECT_FALSE(bad->idempotence.shape);
            const Write* passes = s->write("passes", "#0.x");
            ASSERT_NE(passes, nullptr);
            EXPECT_TRUE(passes->idempotence.shape);
            EXPECT_EQ(passes->idempotence.needsParams, (std::set<uint32_t>{1}));
            EXPECT_TRUE(s->hasEdge("passes", "#0.x", "#1"));
        }

        TEST(EffectSummaries, AParamKeyMadeAnyAtTheCallIsNotIdempotent)
        {
            auto s = summed("fun g(a, i)\n{\n    amountsOf(a, i + 1)\n}\n\n" + amountsOfSource);
            const Write* w = s->write("g", "#0.*.*.amount");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);  // the last key is still `amount`
            auto t = summed("fun set(t, k)\n{\n    t[k] = 1\n}\n\nfun g(a, i)\n{\n    set(a, i + 1)\n}\n");
            const Write* named = t->write("set", "#0.[#1]");
            ASSERT_NE(named, nullptr);
            EXPECT_TRUE(named->idempotence.shape);
            const Write* any = t->write("g", "#0.*");
            ASSERT_NE(any, nullptr);
            EXPECT_FALSE(any->idempotence.shape);
        }

        TEST(EffectSummaries, ACopyOfAnotherEntryIsNotTheOwnValue)
        {
            auto s = summed("fun shift(l)\n{\n    for (var i = 0; i < len(l); i++)\n    {\n        l[i].v = l[i + 1].v\n    }\n}\n");
            const Write* w = s->write("shift", "#0.*.v");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
        }

        TEST(EffectSummaries, AValueCarriedRoundALoopIsNotTheOwnValue)
        {
            auto s = summed("fun rot(l)\n{\n    var prev = 0\n\n    for (var i = 0; i < len(l); i++)\n    {\n"
                            "        var o = l[i].x\n        l[i].x = prev\n        prev = o\n    }\n}\n");
            const Write* w = s->write("rot", "#0.*.x");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
        }

        TEST(EffectSummaries, AValueCarriedToAnotherObjectIsAnEdge)
        {
            auto s = summed("fun mv(a, b)\n{\n    var cur = a\n    var prev = 0\n\n    for (var i = 0; i < 2; i++)\n    {\n"
                            "        var o = cur.x\n        cur.x = prev\n        prev = o\n        cur = b\n    }\n}\n");
            EXPECT_TRUE(s->hasEdge("mv", "#1.x", "#0.x"));
        }

        TEST(EffectSummaries, ACallOfAFunctionNotFollowedMayWriteAnything)
        {
            auto s = summed("fun dupWrite()\n{\n    rows.x = 1\n}\n\nfun dupWrite()\n{\n    rows.y = 2\n}\n\nfun top1()\n{\n    dupWrite()\n}\n");
            EXPECT_EQ(s->summaries.count("dupWrite"), 0u);
            EXPECT_TRUE(s->of("top1").unknown);
            EXPECT_TRUE(s->writeTexts("top1").count("?"));
        }

        TEST(EffectSummaries, AValueCalledMayWriteAnythingAndReturnAnything)
        {
            auto s = summed("fun cb(f, t)\n{\n    return f(t)\n}\n");
            EXPECT_TRUE(s->writeTexts("cb").count("?"));
            ASSERT_EQ(s->of("cb").returns.size(), 1u);
            EXPECT_EQ(s->locs.text(s->of("cb").returns[0]), "?");
        }

        TEST(EffectSummaries, AnEngineNativeSeesOnlyWhatItIsHanded)
        {
            auto s = summed("fun t(a)\n{\n    return someNative(a)\n}\n");
            EXPECT_TRUE(s->of("t").unknown);
            EXPECT_EQ(s->writeTexts("t"), (std::set<std::string>{"#0.*"}));
            std::set<std::string> returns;

            for (auto r : s->of("t").returns)
                returns.insert(s->locs.text(r));

            // What it is handed, and a table of its own
            EXPECT_EQ(returns, (std::set<std::string>{"#0", "#0.*", "in:@0"}));
        }

        TEST(EffectSummaries, ADefineIsAnEdgeOfItsGlobal)
        {
            Locations locs;
            auto statements = parsed("var index = rows[0]\n");
            ASSERT_EQ(statements.size(), 1u);
            auto ir = buildTopLevel(statements[0], locs, [](const std::string&) { return true; }, NativeFacts(nullptr));

            const std::map<std::string, Summary> none;
            const std::set<std::string> nothing;
            const NativeFacts natives(nullptr);  // The evaluator keeps it
            Evaluator evaluator(locs, none, [nothing](const std::string& n) { return nothing.count(n) > 0; },
                                [nothing](const std::string& n) { return nothing.count(n) > 0; }, natives);

            const Summary s = evaluator.evaluate(ir);
            ASSERT_EQ(s.edges.size(), 1u);
            EXPECT_EQ(locs.text(s.edges[0].at), "g:index");
            EXPECT_EQ(locs.text(s.edges[0].value), "g:rows.*");
            EXPECT_TRUE(s.rebinds.empty());
        }

        TEST(EffectSummaries, AnArgumentThisBodyWritesIsNotInvariant)
        {
            auto s = summed("fun selfLen(t)\n{\n    t.n = len(t)\n}\n");
            const Write* w = s->write("selfLen", "#0.n");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);

            auto c = summed("fun add(a, b)\n{\n    a.n = b.n + 1\n}\n\nfun twice(t)\n{\n    add(t, t)\n}\n");
            const Write* inner = c->write("add", "#0.n");
            ASSERT_NE(inner, nullptr);
            EXPECT_TRUE(inner->idempotence.shape);
            EXPECT_EQ(inner->idempotence.needsParams, (std::set<uint32_t>{1}));
            const Write* twice = c->write("twice", "#0.n");
            ASSERT_NE(twice, nullptr);
            EXPECT_FALSE(twice->idempotence.shape);
        }

        TEST(EffectSummaries, AGlobalNeededAndWrittenIsNotInvariant)
        {
            auto s = summed("fun put(t)\n{\n    t.x = level\n}\n\nfun both()\n{\n    put(level)\n}\n");
            const Write* w = s->write("both", "g:level.x");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
        }

        TEST(EffectSummaries, AFieldOfAnObjectWrittenElsewhereStaysInvariant)
        {
            auto s = summed("fun copyField(t)\n{\n    t.y = t.x\n}\n");
            const Write* w = s->write("copyField", "#0.y");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
            EXPECT_EQ(w->idempotence.needsParams, (std::set<uint32_t>{0}));
        }

        TEST(EffectSummaries, ASplitListIsATableThatCanBeWritten)
        {
            auto s = summed("fun viaFresh(s, r)\n{\n    var l = split(s, \",\")\n    push(l, r)\n    l[1].x = 5\n}\n");
            EXPECT_TRUE(s->writeTexts("viaFresh").count("@0.*"));
            EXPECT_TRUE(s->writeTexts("viaFresh").count("@0.*.x"));
            EXPECT_TRUE(s->hasEdge("viaFresh", "@0.*", "#1"));

            // A new list on each run, as a literal is
            auto k = summed("fun keep(t, s)\n{\n    t.parts = split(s, \",\")\n}\n");
            const Write* w = k->write("keep", "#0.parts");
            ASSERT_NE(w, nullptr);
            EXPECT_FALSE(w->idempotence.shape);
        }

        TEST(EffectSummaries, AnEntryMovedToAnotherEntryIsASelfEdge)
        {
            auto s = summed("fun shift(l)\n{\n    for (var i = 0; i < len(l); i++)\n    {\n        l[i].v = l[i + 1].v\n    }\n}\n");
            EXPECT_TRUE(s->hasEdge("shift", "#0.*.v", "#0.*.v"));

            // An exact path too: the value carried round the loop is not the slot's own
            auto e = summed("fun same(t)\n{\n    var prev = 0\n\n    for (var i = 0; i < 2; i++)\n    {\n"
                            "        var o = t.a\n        t.a = prev\n        prev = o\n    }\n}\n");
            EXPECT_TRUE(e->hasEdge("same", "#0.a", "#0.a"));
        }

        TEST(EffectSummaries, ASlotRewrittenBetweenTwoReadsIsAnEdgeOfItself)
        {
            // `a` is the old object of t.b, `c` is u: one path, two objects
            auto s = summed("fun f(t, u)\n{\n    var a = t.b\n    t.b = u\n    var c = t.b\n    c.x = a.x\n}\n");
            EXPECT_TRUE(s->hasEdge("f", "#0.b.x", "#0.b.x"));
            EXPECT_TRUE(s->hasEdge("f", "#0.b", "#1"));

            // Rewritten by a callee
            auto called = summed("fun reset(t, u)\n{\n    t.b = u\n}\n\n"
                                 "fun f(t, u)\n{\n    var a = t.b\n    reset(t, u)\n    var c = t.b\n    c.x = a.x\n}\n");
            EXPECT_TRUE(called->hasEdge("f", "#0.b.x", "#0.b.x"));

            // The slot not rewritten: the same object, its own value written back
            auto own = summed("fun g(t)\n{\n    t.b.x = t.b.x\n}\n");
            EXPECT_TRUE(own->of("g").edges.empty());
            const Write* w = own->write("g", "#0.b.x");
            ASSERT_NE(w, nullptr);
            EXPECT_TRUE(w->idempotence.shape);
        }

        TEST(EffectSummaries, AStoreOfAKeyNotKnownIsNeverTheOwnValue)
        {
            auto whole = summed("fun wholeShift(l)\n{\n    for (var i = 0; i < len(l); i++)\n    {\n        l[i] = l[i + 1]\n    }\n}\n");
            EXPECT_TRUE(whole->hasEdge("wholeShift", "#0.*", "#0.*"));

            auto gap = summed("fun gapShift(l, n)\n{\n    l[n + 1] = l[n + 2]\n}\n");
            EXPECT_TRUE(gap->hasEdge("gapShift", "#0.*", "#0.*"));

            // The entry is made before the loop's phis, so no phi of the loop has an operand above it
            auto carry = summed("fun forInCarry(l)\n{\n    var i = 0\n    var prev = 0\n\n    for (var e : l)\n    {\n"
                                "        l[i + 1] = prev\n        prev = e\n        i = i + 1\n    }\n}\n");
            EXPECT_TRUE(carry->hasEdge("forInCarry", "#0.*", "#0.*"));
        }

        TEST(EffectSummaries, ALiteralKeepsTheNeedsOfWhatFillsIt)
        {
            Locations locs;
            auto statements = parsed("var cfg = {a: level}\n");
            ASSERT_EQ(statements.size(), 1u);
            auto ir = buildTopLevel(statements[0], locs, [](const std::string&) { return true; }, NativeFacts(nullptr));

            const std::map<std::string, Summary> none;
            auto no = [](const std::string&) { return false; };
            const NativeFacts natives(nullptr);
            const Summary s = Evaluator(locs, none, no, no, natives).evaluate(ir);

            ASSERT_EQ(s.writes.size(), 1u);
            EXPECT_EQ(locs.text(s.writes[0].at), "@0.a");
            EXPECT_TRUE(s.writes[0].idempotence.shape);
            EXPECT_EQ(s.writes[0].idempotence.needsGlobals, (std::set<std::string>{"level"}));
        }

        TEST(EffectSummaries, MergeWritesItsFirstWithWhatTheSecondHolds)
        {
            auto s = summed("fun m(a, b)\n{\n    return merge(a, b)\n}\n");
            EXPECT_EQ(s->writeTexts("m"), (std::set<std::string>{"#0.*"}));
            EXPECT_FALSE(s->write("m", "#0.*")->idempotence.shape);
            EXPECT_TRUE(s->hasEdge("m", "#0.*", "#1.*"));
            ASSERT_EQ(s->of("m").returns.size(), 1u);
            EXPECT_EQ(s->locs.text(s->of("m").returns[0]), "#0");
            EXPECT_FALSE(s->of("m").unknown);
        }

        TEST(EffectSummaries, CopyAndIndexByMakeATableOfTheEntries)
        {
            for (const std::string call : {"copy(t)", "indexBy(t, \"id\")"})
            {
                auto s = summed("fun c(t)\n{\n    return " + call + "\n}\n");
                EXPECT_TRUE(s->of("c").writes.empty()) << call;
                ASSERT_EQ(s->of("c").returns.size(), 1u) << call;
                EXPECT_EQ(s->locs.text(s->of("c").returns[0]), "@0") << call;
                EXPECT_TRUE(s->hasEdge("c", "@0.*", "#0.*")) << call;
                EXPECT_FALSE(s->of("c").unknown) << call;
            }
        }

        TEST(EffectSummaries, TakeWritesItsFirstAndReturnsAnEntry)
        {
            for (const std::string call : {"pop(l)", "removeAt(l, 0)"})
            {
                auto s = summed("fun p(l)\n{\n    return " + call + "\n}\n");
                EXPECT_EQ(s->writeTexts("p"), (std::set<std::string>{"#0.*"})) << call;
                EXPECT_FALSE(s->write("p", "#0.*")->idempotence.shape) << call;
                std::set<std::string> returns;

                for (auto r : s->of("p").returns)
                    returns.insert(s->locs.text(r));

                EXPECT_EQ(returns, (std::set<std::string>{"#0.*", "none"})) << call;  // none: the list may be empty
            }
        }

        TEST(EffectSummaries, ARebindIsAnEdgeOfItsGlobalThroughACall)
        {
            auto s = summed("fun keep(t)\n{\n    cache = t\n}\n\nfun c(a)\n{\n    keep(a.x)\n}\n");
            EXPECT_TRUE(s->of("keep").rebinds.count("cache"));
            EXPECT_TRUE(s->hasEdge("keep", "g:cache", "#0"));
            EXPECT_TRUE(s->of("c").rebinds.count("cache"));
            EXPECT_TRUE(s->hasEdge("c", "g:cache", "#0.x"));
        }

        TEST(EffectSummaries, DigestIsStableAndNamesTheWrites)
        {
            auto s = summed(amountsOfSource);
            const std::string d = s->of("amountsOf").digest(s->locs);
            EXPECT_EQ(d, s->of("amountsOf").digest(s->locs));
            EXPECT_NE(d.find("#0.[#1].*.amount"), std::string::npos);
        }

        namespace
        {
            using Texts = std::vector<std::string>;

            bool holds(const Texts& texts, const std::string& text)
            {
                return std::find(texts.begin(), texts.end(), text) != texts.end();
            }

            bool anyStartsWith(const Texts& texts, const std::string& prefix)
            {
                return std::any_of(texts.begin(), texts.end(), [&](const std::string& t) { return t.compare(0, prefix.size(), prefix) == 0; });
            }

            bool share(const Texts& a, const Texts& b)
            {
                return std::any_of(a.begin(), a.end(), [&](const std::string& t) { return holds(b, t); });
            }

            // A slot written is a slot of one of the objects of a region
            bool writesInto(const Texts& written, const Texts& region)
            {
                return std::any_of(region.begin(), region.end(), [&](const std::string& object) { return anyStartsWith(written, object + "."); });
            }

            // A program of one file, its statements kept for the questions asked of them
            struct Analyzed
            {
                std::vector<StatementPtr> statements;
                ast::ProgramEffects effects;
                bool usable = false;

                explicit Analyzed(const std::string& source) : statements(parsed(source))
                {
                    usable = effects.analyze({statements}, {}, {}, NativeFacts(nullptr));
                }

                explicit Analyzed(std::vector<StatementPtr> given) : statements(std::move(given))
                {
                    usable = effects.analyze({statements}, {}, {}, NativeFacts(nullptr));
                }

                std::set<std::string> consts() const { return effects.inferredConsts(); }
                bool inferred(const std::string& name) const { return effects.inferredConsts().count(name) > 0; }
            };

            const std::string activitiesSource =
                amountsOfSource +
                "var activities = [{id: \"a\", gains: [{stat: \"s\"}]}, {id: \"b\", gains: [{stat: \"t\", amount: 2}]}]\n"
                "var other = {x: [1]}\n"
                "for (var i = 0; i < len(activities); i++)\n"
                "{\n"
                "    amountsOf(activities[i], \"gains\")\n"
                "}\n";

            const std::string rewrittenSlotSource =
                "fun f(t, u)\n{\n    var a = t.b\n    t.b = u\n    var c = t.b\n    c.x = a.x\n}\n"
                "var inner = {y: 1}\n"
                "var t = {b: {x: inner}}\n"
                "var u = {}\n"
                "f(t, u)\n";
        }

        TEST(ProgramEffects, TheActivityLoopWritesOnlyTheAmounts)
        {
            Analyzed p(activitiesSource);
            ASSERT_TRUE(p.usable);

            const StatementPtr& loop = p.statements.back();
            const Texts written = p.effects.writtenTexts(loop);

            EXPECT_TRUE(holds(written, "g:activities.*.gains.*.amount"));
            EXPECT_FALSE(anyStartsWith(written, "g:other"));
            EXPECT_TRUE(std::is_sorted(written.begin(), written.end()));

            EXPECT_FALSE(share(p.effects.regionsOf("activities"), p.effects.regionsOf("other")));
            EXPECT_TRUE(p.inferred("other"));
            EXPECT_FALSE(p.inferred("activities"));
            EXPECT_TRUE(p.effects.idempotent(loop));
            EXPECT_EQ(p.effects.collapsed(), 0u);
        }

        TEST(ProgramEffects, AWriteThroughAnAliasWritesTheOriginal)
        {
            Analyzed p("var rows = [{a: 1}, {a: 2}]\nvar index = {}\nindex[\"x\"] = rows[0]\nindex[\"x\"].a = 5\n");
            EXPECT_FALSE(p.inferred("rows"));
            EXPECT_FALSE(p.inferred("index"));
        }

        TEST(ProgramEffects, AListAssignedToATypedGlobalIsWritten)
        {
            // ys: [float] converts the list it is given in place: xs is rewritten to floats at runtime
            Analyzed typed("var xs = [1, 2]\nvar ys: [float] = [0.0]\nfun f()\n{\n    ys = xs\n}\nf()\n");
            ASSERT_TRUE(typed.usable);
            EXPECT_FALSE(typed.inferred("xs"));

            // Untyped, the same assignment writes nothing into xs
            Analyzed plain("var xs = [1, 2]\nvar ys = [0.0]\nfun f()\n{\n    ys = xs\n}\nf()\n");
            ASSERT_TRUE(plain.usable);
            EXPECT_TRUE(plain.inferred("xs"));
        }

        TEST(ProgramEffects, AGlobalAssignedInAFunctionIsNoConst)
        {
            Analyzed p("var lastAge = 3\nfun f()\n{\n    lastAge = 4\n}\nf()\n");
            EXPECT_FALSE(p.inferred("lastAge"));
        }

        TEST(ProgramEffects, AFunctionDefinedTwiceIsNotFollowed)
        {
            Analyzed p("fun g(t)\n{\n    return 0\n}\nfun g(t)\n{\n    t.x = 1\n}\nvar rows = {x: 0}\ng(rows)\n");
            EXPECT_EQ(p.effects.summaryOf("g"), nullptr);
            EXPECT_FALSE(p.inferred("rows"));
        }

        TEST(ProgramEffects, AFunctionDefinedInTwoFilesIsNotFollowed)
        {
            auto first = parsed("var rows = {x: 0}\nfun g(t)\n{\n    return 0\n}\ng(rows)\n");
            auto second = parsed("fun g(t)\n{\n    t.x = 1\n}\n");

            ast::ProgramEffects effects;
            ASSERT_TRUE(effects.analyze({first, second}, {}, {}, NativeFacts(nullptr)));
            EXPECT_EQ(effects.summaryOf("g"), nullptr);
            EXPECT_EQ(effects.definitions("g"), 2);
            EXPECT_FALSE(effects.invariant("g"));
            EXPECT_EQ(effects.inferredConsts().count("rows"), 0u);
        }

        TEST(ProgramEffects, AConstantVarIsInferred)
        {
            Analyzed p("var lastAge = 30\nvar noBreak = {a: 1}\nfun f()\n{\n    return lastAge\n}\n");
            EXPECT_EQ(p.consts(), (std::set<std::string>{"lastAge", "noBreak"}));
            ASSERT_NE(p.effects.summaryOf("f"), nullptr);
            EXPECT_TRUE(p.effects.summaryOf("f")->reads.count("lastAge"));
            EXPECT_TRUE(p.effects.invariant("lastAge"));
            EXPECT_TRUE(p.effects.invariant("f"));
            EXPECT_TRUE(p.effects.invariant("len"));
            EXPECT_EQ(p.effects.definitions("lastAge"), 1);
        }

        TEST(ProgramEffects, AValueMadeOfConstsIsInferredInTurn)
        {
            Analyzed p("var base = {a: 1}\nvar derived = base.a\nconst fixed = 2\nvar sum = fixed + 1\n");
            EXPECT_EQ(p.consts(), (std::set<std::string>{"base", "derived", "sum"}));
        }

        // Code runs behind what the IR shows: nothing the analysis says may be used
        TEST(ProgramEffects, ACodeBehindAFieldOrALoopGivesUp)
        {
            const std::vector<std::string> sources = {
                "class Box\n{\n    __get(key)\n    {\n        return 1\n    }\n}\nvar x = 1\nx\n",
                "class Box\n{\n    __iter()\n    {\n        return 1\n    }\n}\nvar x = 1\nx\n",
                "fun __get(t, k)\n{\n    return 1\n}\nvar x = 1\nx\n",
                "fun g(t, k)\n{\n    return 1\n}\nvar t = {}\nt.__get = g\nvar x = 1\nx\n",
                "fun g(t, k)\n{\n    return 1\n}\nvar t = {}\nt[\"__get\"] = g\nvar x = 1\nx\n",
                "fun g(t, k)\n{\n    return 1\n}\nvar t = {__set: g}\nvar x = 1\nx\n",
                "fun __set(t, k, v)\n{\n    return 1\n}\nvar x = 1\nx\n",
                "fun __iter(t)\n{\n    return 1\n}\nvar x = 1\nx\n",
                "fun __next(t)\n{\n    return 1\n}\nvar x = 1\nx\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(source);
                EXPECT_FALSE(p.usable) << source;
                EXPECT_TRUE(p.consts().empty()) << source;
                EXPECT_FALSE(p.effects.invariant("x")) << source;
                EXPECT_FALSE(p.effects.invariant("len")) << source;
                EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(p.statements.back()), {"x"})) << source;
                EXPECT_FALSE(p.effects.idempotent(p.statements.back())) << source;
            }
        }

        TEST(ProgramEffects, ACollapseIsOnlyReported)
        {
            // A value that may be any of 300 fields: past the guard, it is the unknown
            std::string body = "fun many(t, c)\n{\n    var v = t.k0\n";

            for (int i = 1; i < 300; ++i)
                body += "    if (c == " + std::to_string(i) + ")\n    {\n        v = t.k" + std::to_string(i) + "\n    }\n";

            body += "    return v\n}\nvar kept = 1\n";

            Analyzed p(body);
            EXPECT_TRUE(p.usable);
            EXPECT_GT(p.effects.collapsed(), 0u);
            EXPECT_TRUE(p.inferred("kept"));

            // What the value names is written: that is any location
            Analyzed q(body + "var rows = {x: 1}\nfun put(t, c)\n{\n    var v = many(t, c)\n    v.x = 1\n}\n");
            EXPECT_TRUE(q.usable);
            EXPECT_TRUE(q.consts().empty());
        }

        TEST(ProgramEffects, AGlobalNotDefinedIsAnInput)
        {
            Analyzed p("var copyOf = character\nvar made = {}\nmade.a = 1\ncharacter.x = 1\nvar fine = 1\n");
            EXPECT_FALSE(p.inferred("copyOf"));
            EXPECT_TRUE(p.inferred("fine"));
            EXPECT_FALSE(p.effects.invariant("character"));

            // Refused, even named as a target or held by one
            const StatementPtr& write = p.statements[3];
            EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(write), {"character"}));

            Analyzed held("var holder = {c: character}\nfun w()\n{\n    return 1\n}\nholder.c.x = 1\n");
            EXPECT_FALSE(held.effects.onlyMakes(held.effects.effectsOf(held.statements.back()), {"holder", "character"}));
        }

        TEST(ProgramEffects, WhatOnlyMakesAccepts)
        {
            Analyzed p(
                "const places = {a: 1}\n"
                "const byId = {}\n"
                "const plain = {n: 1}\n"
                "byId.a = 1\n"
                "plain.n = places.a\n"
                "for (var i = 0; i < 2; i++)\n"
                "{\n"
                "    var mine = {}\n"
                "    mine.x = i\n"
                "}\n"
                "var count = 0\n"
                "count = 1\n"
                "const later = {}\n"
                "later.b = character\n");

            const auto& s = p.statements;
            EXPECT_TRUE(p.effects.onlyMakes(p.effects.effectsOf(s[3]), {"byId"}));
            EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(s[3]), {"places"}));

            // Reads a const, writes another's
            EXPECT_TRUE(p.effects.onlyMakes(p.effects.effectsOf(s[4]), {"plain"}));
            EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(s[4]), {"byId"}));

            // A table made by the statement itself, that no global holds
            EXPECT_TRUE(p.effects.onlyMakes(p.effects.effectsOf(s[5]), {"byId"}));

            // A rebind; an input read
            EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(s[7]), {"count"}));
            EXPECT_FALSE(p.effects.onlyMakes(p.effects.effectsOf(s[9]), {"later"}));
        }

        TEST(ProgramEffects, ANativeNotKnownIsRefusedByOnlyMakes)
        {
            Analyzed p("const a = {}\nengineCall(1)\n");
            const auto e = p.effects.effectsOf(p.statements.back());
            EXPECT_TRUE(e.unknown);
            EXPECT_FALSE(p.effects.onlyMakes(e, {"a"}));
            EXPECT_FALSE(p.effects.idempotent(p.statements.back()));
        }

        TEST(ProgramEffects, AModulesOwnParseIsFoundByItsStatements)
        {
            const std::string module = "const places = {a: 1}\nconst byId = {}\nbyId.a = places.a\n";
            auto script = parsed("var out = 1\n");
            auto analyzed = parsed(module);

            ast::ProgramEffects effects;
            ASSERT_TRUE(effects.analyze({script, analyzed}, {}, {}, NativeFacts(nullptr)));

            EXPECT_EQ(effects.fileOf(parsed(module)), 1);
            EXPECT_TRUE(effects.joinsInFile(1)[2].joined);
            EXPECT_EQ(effects.joinsInFile(1)[2].target, 1u);

            // Any statement of another kind or name at an index: not that file
            EXPECT_EQ(effects.fileOf(parsed("const places = {a: 1}\nconst byId = {}\n{\n    var k = 1\n}\n")), ast::ProgramEffects::NoFile);
            EXPECT_EQ(effects.fileOf(parsed("const places = {a: 1}\nconst other = {}\nbyId.a = places.a\n")), ast::ProgramEffects::NoFile);
            EXPECT_EQ(effects.fileOf(parsed("const places = {a: 1}\nconst byId = {}\n")), ast::ProgramEffects::NoFile);
        }

        TEST(ProgramEffects, AStatementNotOfTheProgramIsRefused)
        {
            const std::string source = "const places = {a: 1}\nconst byId = {}\nbyId.a = places.a\n";
            Analyzed p(source);

            const auto again = parsed(source);
            const auto e = p.effects.effectsOf(again.back());
            EXPECT_TRUE(e.unknown);
            EXPECT_FALSE(p.effects.onlyMakes(e, {"byId"}));
            EXPECT_FALSE(p.effects.idempotent(again.back()));

            EXPECT_EQ(p.effects.fileOf(parsed("const other = 1\n")), ast::ProgramEffects::NoFile);
        }

        TEST(ProgramEffects, FilesThatCannotBeToldApartJoinNothing)
        {
            const std::string twin = "const t = {}\nt.a = 1\n";
            const std::string other = "const u = {}\nu.a = 1\nconst t = {}\nt.b = 1\n";
            const std::string same = "for (var i = 0; i < 2; i++)\n{\n    i\n}\n";

            ast::ProgramEffects effects;
            ASSERT_TRUE(effects.analyze({parsed(twin), parsed(twin), parsed(other)}, {}, {}, NativeFacts(nullptr)));
            EXPECT_EQ(effects.fileOf(parsed(twin)), ast::ProgramEffects::TwinFiles);
            EXPECT_FALSE(effects.joinsInFile(0)[1].joined);
            EXPECT_FALSE(effects.joinsInFile(1)[1].joined);
            EXPECT_TRUE(effects.joinsInFile(2)[1].joined);
            EXPECT_FALSE(effects.decided(0));
            EXPECT_FALSE(effects.decided(1));
            EXPECT_TRUE(effects.decided(2));
            EXPECT_FALSE(effects.invariant("t"));

            ast::ProgramEffects two;
            ASSERT_TRUE(two.analyze({parsed("var out = 1\n"), parsed(same), parsed(same)}, {}, {}, NativeFacts(nullptr)));
            EXPECT_EQ(two.fileOf(parsed(same)), ast::ProgramEffects::TwinFiles);
        }

        TEST(ProgramEffects, ARegionHoldsWhatItsGlobalIsGiven)
        {
            Analyzed p("var rows = [{a: 1}]\nvar index = {}\nvar apart = {b: {}}\nindex.x = rows\n");
            EXPECT_TRUE(holds(p.effects.regionsOf("index"), "g:index"));
            EXPECT_TRUE(holds(p.effects.regionsOf("index"), "g:rows"));
            EXPECT_TRUE(share(p.effects.regionsOf("index"), p.effects.regionsOf("rows")));
            EXPECT_FALSE(share(p.effects.regionsOf("index"), p.effects.regionsOf("apart")));
            EXPECT_TRUE(p.effects.regionsOf("nothing").empty());
        }

        // A list's entries are one key, as they move when the list changes; a string key holding a dot
        // and digits ("x.1") is a key of its own, no list's entry
        TEST(ProgramEffects, AKeyWithADotAndDigitsIsNoListEntry)
        {
            Analyzed p("const t = {}\nt[\"x.1\"] = {v: 1}\nt[\"y.1\"] = {w: 2}\nconst c = {k: t[\"y.1\"]}\n"
                       "fun f() { t[\"x.1\"].v = 3 }\nf()\nprint(c)\n");
            ASSERT_TRUE(p.usable);
            EXPECT_TRUE(holds(p.effects.regionsOf("c"), "g:t.y.1"));
            EXPECT_FALSE(holds(p.effects.regionsOf("c"), "g:t.*"));
            EXPECT_EQ(p.effects.writtenTexts(p.statements[5]), Texts{"g:t.x.1.v"});
        }

        TEST(ProgramEffects, ATableStoredElsewhereIsNotWrittenByThatStore)
        {
            Analyzed p("var rows = {a: 1}\nvar index = {}\nindex.x = rows\n");
            EXPECT_TRUE(p.inferred("rows"));
            EXPECT_FALSE(p.inferred("index"));
        }

        TEST(ProgramEffects, AnEdgeAtAnythingReachesEveryGlobal)
        {
            // `v` is the unknown: rows may be stored anywhere
            Analyzed p(
                "var cb = 1\n"
                "var rows = {a: 1}\n"
                "var apart = {b: 1}\n"
                "fun put()\n"
                "{\n"
                "    var v = cb()\n"
                "    v.x = rows\n"
                "}\n"
                "put()\n");

            EXPECT_TRUE(holds(p.effects.regionsOf("apart"), "g:rows"));
            EXPECT_TRUE(holds(p.effects.regionsOf("cb"), "g:rows"));
            EXPECT_TRUE(p.consts().empty());
        }

        TEST(ProgramEffects, AGlobalHoldingAnythingIsWrittenByEverything)
        {
            Analyzed p("var cb = 1\nvar held = cb()\nvar rows = {a: 1}\nrows.a = 2\n");
            EXPECT_TRUE(holds(p.effects.regionsOf("held"), "?"));

            // Any table that escaped may be in it, no other: one no code not followed reaches is made by the statement alone
            Analyzed fresh("var cb = 1\nvar held = cb()\nfor (var i = 0; i < 2; i++)\n{\n    var mine = {}\n    mine.x = i\n}\n");
            EXPECT_TRUE(fresh.effects.onlyMakes(fresh.effects.effectsOf(fresh.statements.back()), {"held"}));

            // A table of a site another statement hands to such code may be in it
            Analyzed handed("var cb = 1\nvar held = cb()\nfun mk() { var t = {}\nt.x = 1\nreturn t }\nstash(mk())\n"
                            "for (var i = 0; i < 2; i++)\n{\n    var mine = mk()\n}\n");
            EXPECT_FALSE(handed.effects.onlyMakes(handed.effects.effectsOf(handed.statements.back()), {"held"}));
        }

        TEST(ProgramEffects, AnEdgeHoldsAtEveryAliasOfItsLocation)
        {
            // c.x = a.x with c = u and a = the old t.b: u's field holds what t.b.x held
            Analyzed p(rewrittenSlotSource);
            EXPECT_TRUE(holds(p.effects.regionsOf("u"), "g:inner"));
            EXPECT_TRUE(share(p.effects.regionsOf("u"), p.effects.regionsOf("inner")));
            EXPECT_FALSE(p.inferred("t"));
            EXPECT_FALSE(p.inferred("u"));
        }

        TEST(ProgramEffects, AWriteThroughAnAliasOfASlotReachesWhatItHolds)
        {
            // t.b holds u, so t.b.x = rows is u.x: what is written through u is the row
            Analyzed p(
                "var rows = [{a: 1}]\n"
                "var t = {b: {}}\n"
                "var u = {}\n"
                "t.b = u\n"
                "t.b.x = rows[0]\n"
                "u.x.a = 5\n");

            EXPECT_TRUE(writesInto(p.effects.writtenTexts(p.statements.back()), p.effects.regionsOf("rows")));
            EXPECT_FALSE(p.inferred("rows"));
        }

        TEST(ProgramEffects, AnEdgesAliasesComeWithNoEndOnASelfEdge)
        {
            Analyzed p(
                "var l = [{v: 1}, {v: 2}]\n"
                "for (var i = 0; i < len(l); i++)\n"
                "{\n"
                "    l[i].v = l[i + 1].v\n"
                "}\n"
                "var next = {n: {n: {}}}\n"
                "next = next.n\n");

            EXPECT_FALSE(p.inferred("l"));
            EXPECT_FALSE(p.inferred("next"));
            EXPECT_EQ(p.effects.collapsed(), 0u);
        }

        TEST(ProgramEffects, AStoreInACallReachesTheAliasOfItsArgument)
        {
            // `index.x` is a row: what is written through the call is the row
            Analyzed p(
                "fun mark(t)\n{\n    t.seen = true\n}\n"
                "var rows = [{a: 1}]\n"
                "var index = {}\n"
                "var quiet = {}\n"
                "index[\"x\"] = rows[0]\n"
                "mark(index.x)\n");

            EXPECT_TRUE(holds(p.effects.writtenTexts(p.statements.back()), "g:index.x.seen"));
            EXPECT_TRUE(writesInto(p.effects.writtenTexts(p.statements.back()), p.effects.regionsOf("rows")));
            EXPECT_FALSE(p.inferred("rows"));
            EXPECT_TRUE(p.inferred("quiet"));
        }

        TEST(ProgramEffects, AnEngineNativeMayWriteAllItIsHanded)
        {
            Analyzed p("var rows = {a: {b: 1}}\nvar inner = rows.a\nvar apart = {c: 1}\nengineCall(rows)\n");
            EXPECT_FALSE(p.inferred("rows"));
            EXPECT_FALSE(p.inferred("inner"));
            EXPECT_TRUE(p.inferred("apart"));
        }

        TEST(ProgramEffects, AnEngineNativeReachesAllTheWayDown)
        {
            Analyzed p("var inner = {y: 1}\nvar mid = {i: inner}\nvar rows = {m: mid}\nvar apart = {c: 1}\nengineCall(rows)\n");
            EXPECT_FALSE(p.inferred("rows"));
            EXPECT_FALSE(p.inferred("mid"));
            EXPECT_FALSE(p.inferred("inner"));
            EXPECT_TRUE(p.inferred("apart"));
            EXPECT_TRUE(holds(p.effects.writtenTexts(p.statements.back()), "g:rows.*"));
            EXPECT_TRUE(writesInto(p.effects.writtenTexts(p.statements.back()), p.effects.regionsOf("inner")));
        }

        TEST(ProgramEffects, AnEngineNativeMayStoreOneArgumentInsideAnother)
        {
            // handed `rows` and `extra`: extra may now be in the table inner holds, so what writes inner's
            // fields may write extra
            Analyzed p(
                "var inner = {y: {}}\n"
                "var rows = {m: inner}\n"
                "var extra = {z: 1}\n"
                "engineCall(rows, extra)\n"
                "const after = {}\n"
                "inner.y.z = 2\n");

            EXPECT_TRUE(holds(p.effects.regionsOf("inner"), "g:extra"));
            EXPECT_TRUE(writesInto(p.effects.writtenTexts(p.statements.back()), p.effects.regionsOf("extra")));
        }

        // A host may call any function by name
        TEST(ProgramEffects, AFunctionNoStatementCallsCounts)
        {
            Analyzed writes("var rows = {x: 0}\nvar apart = {y: 0}\nfun hostOnly()\n{\n    rows.x = 1\n}\n");
            EXPECT_FALSE(writes.inferred("rows"));
            EXPECT_TRUE(writes.inferred("apart"));

            Analyzed rebinds("var age = 1\nfun hostOnly()\n{\n    age = 2\n}\n");
            EXPECT_FALSE(rebinds.inferred("age"));

            Analyzed stores("var rows = {x: 0}\nvar holder = {}\nfun hostOnly()\n{\n    holder.r = rows\n}\n");
            EXPECT_TRUE(share(stores.effects.regionsOf("holder"), stores.effects.regionsOf("rows")));
            EXPECT_FALSE(stores.inferred("holder"));

            // Writing its parameter says nothing of what it may be handed
            Analyzed param("var rows = {x: 0}\nfun set(t, v)\n{\n    t.x = v\n}\n");
            EXPECT_TRUE(param.inferred("rows"));

            // The alias of what it writes
            Analyzed aliased("var rows = {x: 0}\nvar holder = {}\nholder.r = rows\nfun hostOnly()\n{\n    holder.r.x = 1\n}\n");
            EXPECT_FALSE(aliased.inferred("rows"));
        }

        TEST(ProgramEffects, WhatAFunctionMakesAndFillsIsNoWriteOfTheProgram)
        {
            // As testbuilds.pg's withBag: each call makes its own table
            Analyzed p(
                "fun withBag(s)\n{\n    var held = merge({a: 1}, s)\n    held.b = 1\n    return held\n}\n"
                "var rows = [{s: withBag({c: 1})}, {s: withBag({d: 2})}]\n");

            EXPECT_TRUE(p.inferred("rows"));

            // Stored in a table of the program, it is a write of that table
            Analyzed stored("var cache = {}\nfun f()\n{\n    var t = {}\n    cache.t = t\n    t.x = 1\n}\n");
            EXPECT_FALSE(stored.inferred("cache"));

            // A statement that runs it to write a table that exists writes it
            Analyzed written(
                "fun fill(t)\n{\n    var made = {n: 1}\n    t.made = made\n    made.n = 2\n}\n"
                "var rows = {}\n"
                "fill(rows)\n");

            EXPECT_FALSE(written.inferred("rows"));
        }

        TEST(ProgramEffects, AFieldNamedByAParameterMayBeAnyField)
        {
            Analyzed p("var inner = {y: 1}\nvar rows = {x: {}}\nfun host(k)\n{\n    rows[k] = inner\n}\nrows.x.y = 2\n");
            EXPECT_TRUE(writesInto(p.effects.writtenTexts(p.statements.back()), p.effects.regionsOf("inner")));
            EXPECT_FALSE(p.inferred("inner"));
        }

        // The table a call makes may hold one of the program's: only its own slots are nobody else's
        TEST(ProgramEffects, WhatAFunctionsTableHoldsIsTheProgramsStill)
        {
            const std::vector<std::string> sources = {
                "var rows = [{x: 0}]\nfun touch()\n{\n    var c = copy(rows)\n    c[0].x = 1\n}\n",
                "var rows = [{id: \"a\", x: 0}]\nfun touch()\n{\n    var c = indexBy(rows, \"id\")\n    c[\"a\"].x = 1\n}\n",
                "var rows = {x: 0}\nfun touch()\n{\n    var c = [rows]\n    c[0].x = 1\n}\n",
                "var rows = {x: 0}\nfun touch()\n{\n    var c = {a: rows}\n    c.a.x = 1\n}\n",
                "var rows = {x: 0}\nfun touch()\n{\n    var c = {a: rows}\n    engineCall(c)\n}\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(source);
                EXPECT_FALSE(p.inferred("rows")) << source;
            }
        }

        // An engine native's table: nothing is known of it, what is stored in it stays there
        TEST(ProgramEffects, WhatAnEngineTableHoldsIsReachedThroughIt)
        {
            Analyzed local("var base = {n: 0}\nfun f()\n{\n    var l = makeTable()\n    l.r = base\n    l.r.n = 1\n}\n");
            EXPECT_FALSE(local.inferred("base"));

            Analyzed held(
                "var base = {n: 0}\n"
                "var t = {}\n"
                "fun f()\n{\n    t.a = makeTable()\n    t.a.b = base\n    t.a.b.n = 1\n}\n");

            EXPECT_FALSE(held.inferred("base"));
            EXPECT_TRUE(share(held.effects.regionsOf("t"), held.effects.regionsOf("base")));

            // A write into it is no statement making a const
            Analyzed made("const a = {}\nvar l = makeTable()\nl.x = 1\n");
            EXPECT_TRUE(anyStartsWith(made.effects.writtenTexts(made.statements.back()), "in:"));
            StatementEffects known = made.effects.effectsOf(made.statements.back());
            known.unknown = false;
            EXPECT_FALSE(made.effects.onlyMakes(known, {"a", "l"}));
        }

        // A const counts as the same on every run only when all that writes it joins it
        TEST(ProgramEffects, AConstFilledOnEveryRunIsNotInvariant)
        {
            Analyzed filled(
                "const tick = [0]\n"
                "var bump = 0\n"
                "bump = 1\n"
                "push(tick, bump)\n"
                "const table = {v: 0}\n"
                "var age = 0\n"
                "age = len(tick)\n"
                "table.v = age\n"
                "var derived = table.v\n"
                "var out = derived\n");

            EXPECT_FALSE(filled.effects.invariant("tick"));
            EXPECT_FALSE(filled.effects.invariant("table"));
            EXPECT_FALSE(filled.inferred("derived"));
            EXPECT_FALSE(filled.inferred("out"));

            Analyzed passed(
                "const tick = [0]\n"
                "var bump = 0\n"
                "bump = 1\n"
                "push(tick, bump)\n"
                "const table = {v: 0}\n"
                "var age = 0\n"
                "age = len(tick)\n"
                "table.v = age\n"
                "const u = {z: 0}\n"
                "u.z = table.v\n"
                "var out = u.z\n");

            const auto& joined = passed.effects.joinsInFile(0);
            ASSERT_EQ(joined.size(), passed.statements.size());
            EXPECT_FALSE(joined[9].joined);
            EXPECT_FALSE(passed.inferred("out"));
        }

        TEST(ProgramEffects, AConstWrittenByADefinitionIsNotInvariant)
        {
            Analyzed p(
                "const a = {}\n"
                "fun touch(t)\n{\n    t.n = lookup(t, \"n\", 0) + 1\n    return t\n}\n"
                "var b = touch(a)\n"
                "var out = a.n\n");

            EXPECT_FALSE(p.effects.invariant("a"));
            EXPECT_FALSE(p.inferred("b"));
            EXPECT_FALSE(p.inferred("out"));
        }

        TEST(ProgramEffects, AConstWrittenThroughACopyAfterItsRunIsNotInvariant)
        {
            Analyzed p(
                "const rows = [{x: 0}]\n"
                "var age = 0\n"
                "age = 1\n"
                "const seen = {n: 0}\n"
                "for (var i = 0; i < 1; i++)\n"
                "{\n"
                "    var c = copy(rows)\n"
                "    c[0].x = c[0].x + 1\n"
                "    seen.n = 1\n"
                "}\n"
                "var out = rows[0].x\n");

            EXPECT_FALSE(p.effects.invariant("rows"));
            EXPECT_FALSE(p.inferred("out"));
        }

        TEST(ProgramEffects, AConstAllWritersJoinStaysInvariant)
        {
            Analyzed p(
                "const places = [{id: \"a\"}, {id: \"b\"}]\n"
                "const byId = {}\n"
                "for (var i = 0; i < len(places); i++)\n"
                "{\n"
                "    byId[places[i].id] = places[i]\n"
                "}\n"
                "var first = byId[\"a\"]\n"
                "const plain = {a: 1}\n"
                "var read = plain.a\n");

            EXPECT_TRUE(p.effects.invariant("places"));
            EXPECT_TRUE(p.effects.invariant("byId"));
            EXPECT_TRUE(p.effects.invariant("plain"));
            EXPECT_TRUE(p.inferred("first"));
            EXPECT_TRUE(p.inferred("read"));

            // That is what a join is: run once, on the first run, whatever it computes
            Analyzed counted("const count = {n: 0}\ncount.n = count.n + 1\n");
            EXPECT_TRUE(counted.effects.joinsInFile(0)[1].joined);
            EXPECT_TRUE(counted.effects.invariant("count"));

            // Constant entries of two consts set in alternation all join: both stay invariant
            Analyzed alternating("const names = {}\nconst abbr = {}\nnames.a = \"a\"\nabbr.a = \"A\"\nnames.b = \"b\"\nabbr.b = \"B\"\nvar first = names.a\n");
            EXPECT_TRUE(alternating.effects.invariant("names"));
            EXPECT_TRUE(alternating.effects.invariant("abbr"));
            EXPECT_TRUE(alternating.inferred("first"));

            for (size_t i = 2; i < 6; ++i)
                EXPECT_TRUE(alternating.effects.joinsInFile(0)[i].joined) << i;
        }

        TEST(ProgramEffects, AConstantFillOfAConstWrittenOnEveryRunDoesNotJoin)
        {
            // `t.n = t.n + 1` runs on every run (`out` closed its run): t is not invariant, and the
            // constant entry set in its run is no longer joined, as the pass without the analysis does
            Analyzed p("const t = {n: 0}\nvar k = 5\nt.n = 1\nvar out = 0\nt.n = t.n + 1\nout = t.n\n");

            EXPECT_TRUE(p.inferred("k"));
            EXPECT_FALSE(p.effects.invariant("t"));

            for (const auto& join : p.effects.joinsInFile(0))
                EXPECT_FALSE(join.joined);

            // Right after its const, with nothing found between, it is part of the const as the pass
            // without the analysis has it, invariant or not
            Analyzed plain("const t = {n: 0}\nt.n = 1\nvar out = 0\nt.n = t.n + 1\nout = t.n\n");

            EXPECT_FALSE(plain.effects.invariant("t"));
            EXPECT_TRUE(plain.effects.joinsInFile(0)[1].joined);
            EXPECT_FALSE(plain.effects.joinsInFile(0)[3].joined);
        }

        TEST(ProgramEffects, ALosingConstCanUnjoinAnother)
        {
            // second.k reads base: it joins only while base is the same on every run, and it is not
            Analyzed p(
                "const base = {n: 0}\n"
                "var cut = 0\n"
                "cut = 1\n"
                "base.n = cut\n"
                "const second = {k: 0}\n"
                "second.k = base.n\n"
                "var out = second.k\n");

            EXPECT_FALSE(p.effects.invariant("base"));
            EXPECT_FALSE(p.effects.joinsInFile(0)[5].joined);
            EXPECT_FALSE(p.effects.invariant("second"));
            EXPECT_FALSE(p.inferred("out"));
        }

        TEST(ProgramEffects, AnOpenConstThatIsNotTheSameStopsAJoinThatReadsIt)
        {
            // a stays open past b, and is written on every run later: b.m cannot be made from it once
            Analyzed p(
                "const a = {n: 0}\n"
                "const b = {m: 0}\n"
                "b.m = a.n\n"
                "var gate = 0\n"
                "gate = 1\n"
                "a.n = a.n + 1\n"
                "var out = 0\n"
                "out = b.m\n");

            EXPECT_FALSE(p.effects.invariant("a"));
            EXPECT_FALSE(p.effects.joinsInFile(0)[2].joined);
            EXPECT_FALSE(p.effects.invariant("b"));

            // A const that is reads as one, open or not
            Analyzed fine("const a = {n: 1}\nconst b = {m: 0}\nb.m = a.n\n");
            EXPECT_TRUE(fine.effects.joinsInFile(0)[2].joined);
            EXPECT_TRUE(fine.effects.invariant("a"));
            EXPECT_TRUE(fine.effects.invariant("b"));
        }

        TEST(ProgramEffects, NothingJoinsBeforeAFunctionItCalls)
        {
            Analyzed direct("const a = {n: 0}\nfun fill(t)\n{\n    t.n = 1\n}\nfill(a)\n");
            EXPECT_FALSE(direct.effects.joinsInFile(0)[2].joined);
            EXPECT_FALSE(direct.effects.invariant("a"));

            // Through what it calls
            Analyzed through(
                "fun outer(t)\n{\n    inner(t)\n}\n"
                "const a = {n: 0}\n"
                "fun inner(t)\n{\n    t.n = 1\n}\n"
                "outer(a)\n");

            EXPECT_FALSE(through.effects.joinsInFile(0)[3].joined);

            // Defined before the const, it is there
            Analyzed before("fun fill(t)\n{\n    t.n = 1\n}\nconst a = {n: 0}\nfill(a)\n");
            EXPECT_TRUE(before.effects.joinsInFile(0)[2].joined);
            EXPECT_TRUE(before.effects.invariant("a"));

            // A constant fill calls nothing: it follows its const past a function
            Analyzed fill("const a = {n: 0}\nfun f()\n{\n    return 1\n}\na.n = 1\n");
            EXPECT_TRUE(fill.effects.joinsInFile(0)[2].joined);
        }

        TEST(ProgramEffects, RunOrderFollowsTheImports)
        {
            using Imports = std::vector<std::vector<std::pair<size_t, size_t>>>;

            auto helper = parsed("fun fill(t)\n{\n    t.n = 1\n}\n");
            auto module = parsed("const a = {n: 0}\nfill(a)\n");
            auto first = parsed("import \"h\"\nimport \"m\"\n");
            auto last = parsed("import \"m\"\nimport \"h\"\n");

            // Run before the const, in another file
            ast::ProgramEffects before;
            ASSERT_TRUE(before.analyze({first, helper, module}, Imports{{{0, 1}, {1, 2}}, {}, {}}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(before.joinsInFile(2)[1].joined);

            // After it
            ast::ProgramEffects after;
            ASSERT_TRUE(after.analyze({last, module, helper}, Imports{{{0, 1}, {1, 2}}, {}, {}}, {}, NativeFacts(nullptr)));
            EXPECT_FALSE(after.joinsInFile(1)[1].joined);

            // A module imports what it uses, above its const or below it
            auto above = parsed("import \"h\"\nconst a = {n: 0}\nfill(a)\n");
            auto below = parsed("const a = {n: 0}\nimport \"h\"\nfill(a)\n");
            auto script = parsed("import \"m\"\n");

            ast::ProgramEffects inAbove, inBelow;
            ASSERT_TRUE(inAbove.analyze({script, above, helper}, Imports{{{0, 1}}, {{0, 2}}, {}}, {}, NativeFacts(nullptr)));
            ASSERT_TRUE(inBelow.analyze({script, below, helper}, Imports{{{0, 1}}, {{1, 2}}, {}}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(inAbove.joinsInFile(1)[2].joined);
            EXPECT_FALSE(inBelow.joinsInFile(1)[2].joined);
        }

        TEST(ProgramEffects, AFileReachedTwiceJoinsNoStatementThatReads)
        {
            // Imported by the script and by m: it runs twice a run, and `c0.n = c0.n + 1` counts both.
            // Its constant entry is the same at each import: it joins as the plain walk has it
            using Imports = ast::FileImports;
            auto script = parsed("import \"m\"\nimport \"h\"\nvar out = c0.n\n");
            auto m = parsed("import \"h\"\n");
            auto h = parsed("const c0 = {n: 1}\nc0.k = 5\nc0.n = c0.n + 1\n");

            ast::ProgramEffects twice;
            ASSERT_TRUE(twice.analyze({script, m, h}, Imports{{{0, 1}, {1, 2}}, {{0, 2}}, {}}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(twice.joinsInFile(2)[1].joined);
            EXPECT_FALSE(twice.joinsInFile(2)[2].joined);
            EXPECT_FALSE(twice.invariant("c0"));

            // Imported once, it joins
            auto once = parsed("import \"h\"\nvar out = c0.n\n");

            ast::ProgramEffects single;
            ASSERT_TRUE(single.analyze({once, h}, Imports{{{0, 1}}, {}}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(single.joinsInFile(1)[2].joined);
            EXPECT_TRUE(single.invariant("c0"));
        }

        TEST(ProgramEffects, AJoinDoesNotGoBackInARun)
        {
            Analyzed writes("const a = {n: 0}\nconst b = {k: 7}\na.n = b.k\na.n = 5\nvar out = a.n\n");
            EXPECT_FALSE(writes.effects.joinsInFile(0)[3].joined);
            EXPECT_FALSE(writes.effects.invariant("a"));

            // It wrote a before b was made, and a stays open: a.n = b.k reads a const now lost
            EXPECT_FALSE(writes.effects.joinsInFile(0)[2].joined);
            EXPECT_FALSE(writes.inferred("out"));

            // Constant entries of distinct consts are independent: one may go back past another
            Analyzed fills("const a = {n: 0}\nconst b = {k: 7}\nb.k = 1\na.n = 5\nb.k = 2\n");
            EXPECT_TRUE(fills.effects.joinsInFile(0)[2].joined);
            EXPECT_TRUE(fills.effects.joinsInFile(0)[3].joined);
            EXPECT_TRUE(fills.effects.joinsInFile(0)[4].joined);
            EXPECT_TRUE(fills.effects.invariant("a"));
            EXPECT_TRUE(fills.effects.invariant("b"));

            // Not past a statement that may read its const: it ends the run, and what follows does
            // not join either
            Analyzed ended("const a = {n: 0}\nconst b = {k: 7}\nb.k = 1\nb.k = b.k + 1\na.n = 5\nvar out = a.n\n");
            EXPECT_TRUE(ended.effects.joinsInFile(0)[2].joined);
            EXPECT_TRUE(ended.effects.joinsInFile(0)[3].joined);
            EXPECT_FALSE(ended.effects.joinsInFile(0)[4].joined);
            EXPECT_FALSE(ended.effects.invariant("a"));
            EXPECT_FALSE(ended.inferred("out"));

            // In order, each stays
            Analyzed forward("const a = {n: 0}\nconst b = {k: 7}\na.n = 5\nb.k = 1\nb.k = a.n\n");
            EXPECT_TRUE(forward.effects.joinsInFile(0)[2].joined);
            EXPECT_TRUE(forward.effects.joinsInFile(0)[3].joined);
            EXPECT_TRUE(forward.effects.joinsInFile(0)[4].joined);
        }

        TEST(ProgramEffects, AReturnInATopLevelStatementGivesUp)
        {
            const std::vector<std::string> sources = {
                "var x = 1\nreturn 2\n",
                "var x = 1\nif (x == 1)\n{\n    return 2\n}\n",
                "var x = 1\nif (x == 2)\n{\n    x\n}\nelse\n{\n    return 2\n}\n",
                "var x = 1\nwhile (x == 1)\n{\n    return 2\n}\n",
                "var x = 1\nfor (var i = 0; i < 2; i++)\n{\n    return 2\n}\n",
                "var x = 1\nfor (var i : list)\n{\n    return 2\n}\n",
                "var x = 1\n{\n    {\n        return 2\n    }\n}\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(source);
                EXPECT_FALSE(p.usable) << source;
                EXPECT_TRUE(p.consts().empty()) << source;
            }

            ast::ProgramEffects effects;
            EXPECT_FALSE(effects.analyze({parsed("var x = 1\n"), parsed("if (x == 1)\n{\n    return 2\n}\n")}, {}, {}, NativeFacts(nullptr)));

            // A function's own return is its own
            Analyzed function("var x = 1\nfun f()\n{\n    return 2\n}\n");
            EXPECT_TRUE(function.usable);
            EXPECT_TRUE(function.inferred("x"));
        }

        TEST(ProgramEffects, FactsCarryWhatWasDecidedForAConst)
        {
            Analyzed joined("const t = {a: 1}\nt.b = 2\n");
            Analyzed apart("const t = {a: 1}\nvar k = 0\nk = 1\nt.b = 2\n");

            EXPECT_NE(joined.effects.factsOf({"t"}).find("1 joins t"), std::string::npos);
            EXPECT_NE(apart.effects.factsOf({"t", "k"}).find("nothing;"), std::string::npos);

            // A join that rests on a function of another file: the facts move with it
            ast::ProgramEffects on, off;
            auto module = parsed("const t = {a: 1}\nt.b = read()\n");
            ASSERT_TRUE(on.analyze({parsed("const k = 1\nfun read()\n{\n    return k\n}\n"), module}, {}, {}, NativeFacts(nullptr)));
            ASSERT_TRUE(off.analyze({parsed("var k = 1\nk = 2\nfun read()\n{\n    return k\n}\n"), module}, {}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(on.joinsInFile(1)[1].joined);
            EXPECT_FALSE(off.joinsInFile(1)[1].joined);
            EXPECT_NE(on.factsOf({"t"}), off.factsOf({"t"}));
        }

        TEST(ProgramEffects, ANativeReboundIsNoNative)
        {
            Analyzed p(
                "var base = {n: 0}\n"
                "fun mine(t)\n{\n    t.n = t.n + 1\n    return t.n\n}\n"
                "len = mine\n"
                "var r = 0\n"
                "r = len(base)\n"
                "var out = 0\n"
                "out = base.n\n");

            EXPECT_FALSE(p.inferred("base"));
            EXPECT_FALSE(p.effects.invariant("len"));
            EXPECT_GT(p.effects.definitions("len"), 0);
            EXPECT_TRUE(p.effects.effectsOf(p.statements[4]).unknown);
        }

        TEST(ProgramEffects, AFunctionThatWritesAnythingBlocksEveryConst)
        {
            Analyzed p("var kept = 1\nfun hostOnly(f)\n{\n    f()\n}\n");
            EXPECT_TRUE(p.consts().empty());
        }

        TEST(ProgramEffects, AFunctionNotFollowedCountsToo)
        {
            Analyzed twice("var rows = {x: 0}\nvar age = 1\nfun g()\n{\n    return 0\n}\nfun g()\n{\n    rows.x = 1\n    age = 2\n}\n");
            EXPECT_FALSE(twice.inferred("rows"));
            EXPECT_FALSE(twice.inferred("age"));

            Analyzed rebound("var rows = {x: 0}\nfun g()\n{\n    rows.x = 1\n}\ng = 1\n");
            EXPECT_EQ(rebound.effects.summaryOf("g"), nullptr);
            EXPECT_FALSE(rebound.inferred("rows"));
            EXPECT_FALSE(rebound.effects.invariant("g"));
        }

        TEST(ProgramEffects, AStatementThatWritesAnythingBlocksEveryConst)
        {
            Analyzed p("var kept = 1\nvar cb = 1\ncb()\n");
            EXPECT_TRUE(p.consts().empty());

            Analyzed closure("var kept = 1\nvar f = fun()\n{\n    return 1\n}\n");
            EXPECT_TRUE(closure.consts().empty());
        }

        TEST(ProgramEffects, ATableHoldingOthersLeavesThemConsts)
        {
            Analyzed p("var a = {x: 1}\nvar b = {y: 1}\nvar c = {a: a, b: b}\n");
            EXPECT_EQ(p.consts(), (std::set<std::string>{"a", "b", "c"}));
            EXPECT_TRUE(share(p.effects.regionsOf("c"), p.effects.regionsOf("a")));
        }

        TEST(ProgramEffects, TwoTablesStoredInOneSlotStayApart)
        {
            Analyzed p("var y = {f: 1}\nvar z = {f: 1}\nvar x = {}\nx.a = y\nx.a = z\ny.f = 2\n");
            EXPECT_FALSE(p.inferred("y"));
            EXPECT_TRUE(p.inferred("z"));
            EXPECT_FALSE(share(p.effects.regionsOf("y"), p.effects.regionsOf("z")));
        }

        TEST(ProgramEffects, EntriesStoredInOneTableStayApart)
        {
            Analyzed p(
                "var y = {f: 1}\n"
                "var z = {f: 1}\n"
                "var x = []\n"
                "push(x, y)\n"
                "for (var i = 0; i < 2; i++)\n"
                "{\n"
                "    x[i] = z\n"
                "}\n"
                "y.f = 2\n");

            EXPECT_FALSE(p.inferred("y"));
            EXPECT_TRUE(p.inferred("z"));
            EXPECT_FALSE(share(p.effects.regionsOf("y"), p.effects.regionsOf("z")));
        }

        TEST(ProgramEffects, AWriteOfAFieldLeavesItsSiblingsAlone)
        {
            Analyzed p("var rows = {list: [1], n: 0}\nvar held = {n: 0, list: rows}\nheld.n = 1\n");
            EXPECT_TRUE(p.inferred("rows"));
        }

        TEST(ProgramEffects, IdempotentAsksEveryWriteAndWhatItNeeds)
        {
            Analyzed p(
                "var level = 1\n"
                "var rows = {x: 0, y: 0, n: 0}\n"
                "const fixed = 2\n"
                "rows.x = 3\n"
                "rows.y = fixed\n"
                "rows.n = rows.n + 1\n"
                "rows.y = level\n"
                "level = 2\n");

            EXPECT_TRUE(p.effects.idempotent(p.statements[3]));
            EXPECT_TRUE(p.effects.idempotent(p.statements[4]));
            EXPECT_FALSE(p.effects.idempotent(p.statements[5]));
            EXPECT_FALSE(p.effects.idempotent(p.statements[6]));  // level is rebound
            EXPECT_FALSE(p.effects.idempotent(p.statements[7]));  // a rebind is no write, and no fixed value
        }

        TEST(ProgramEffects, FactsAreTheSameFromOneCompileToTheNext)
        {
            Analyzed a(activitiesSource), b(activitiesSource);

            const std::set<std::string> names{"activities", "other", "amountsOf", "len", "total"};

            EXPECT_EQ(a.effects.factsOf(names), b.effects.factsOf(names));
            EXPECT_NE(a.effects.factsOf(names).find("var other;"), std::string::npos);
        }

        TEST(ProgramEffects, FactsTellOnlyWhatWasDecidedForTheFilesHeld)
        {
            // What the file is made of differs, what was decided for it does not: it is the same module
            auto module = parsed("const t = {a: 1}\nt.b = read()\n");
            ast::ProgramEffects one, other;
            ASSERT_TRUE(one.analyze({parsed("fun read()\n{\n    return 1\n}\n"), module}, {}, {}, NativeFacts(nullptr)));
            ASSERT_TRUE(other.analyze({parsed("const k = {a: 1}\nvar seen = k\nfun read()\n{\n    return seen.a\n}\n"), module}, {}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(one.joinsInFile(1)[1].joined);
            EXPECT_TRUE(other.joinsInFile(1)[1].joined);
            EXPECT_EQ(one.factsOf({"t"}), other.factsOf({"t"}));

            // A file not all of whose names are held is not what the module is made of
            ast::ProgramEffects held;
            ASSERT_TRUE(held.analyze({parsed("const t = {a: 1}\nt.b = 2\nvar other = 1\n")}, {}, {}, NativeFacts(nullptr)));
            EXPECT_TRUE(held.factsOf({"t"}).empty());
            EXPECT_FALSE(held.factsOf({"t", "other"}).empty());

            // A file taken for another gets the plain fills: no file decided like it may stand in for it
            ast::ProgramEffects twins;
            ASSERT_TRUE(twins.analyze({parsed("const t = {a: 1}\nt.b = 2\n"), parsed("const t = {a: 2}\nt.b = 3\n")}, {}, {}, NativeFacts(nullptr)));
            EXPECT_NE(twins.factsOf({"t"}).find("plain;"), std::string::npos);

            // A file's line is by its origin: another file of the same names is not it
            const auto line = parsed("const t = {a: 1}\nt.b = 2\n");
            ast::ProgramEffects here, there;
            ASSERT_TRUE(here.analyze({line}, {}, {"f.pg#1"}, NativeFacts(nullptr)));
            ASSERT_TRUE(there.analyze({line}, {}, {"s.pg#1"}, NativeFacts(nullptr)));
            EXPECT_NE(here.factsOf({"t"}).find("f.pg#1:"), std::string::npos);
            EXPECT_NE(here.factsOf({"t"}), there.factsOf({"t"}));

            // A file that declares nothing has nothing to tell
            ast::ProgramEffects nameless;
            ASSERT_TRUE(nameless.analyze({parsed("import \"m\"\n")}, {}, {"n.pg#1"}, NativeFacts(nullptr)));
            EXPECT_TRUE(nameless.factsOf({"t"}).empty());
        }

        TEST(ProgramEffects, EffectsOfAStatementAreItsOwn)
        {
            Analyzed p("var rows = {x: 0}\nvar index = {}\nvar age = 1\nindex.r = rows\nage = rows.x\n");

            const auto store = p.effects.effectsOf(p.statements[3]);
            EXPECT_TRUE(store.reads.count("rows"));
            EXPECT_TRUE(store.reads.count("index"));
            ASSERT_EQ(store.writes.size(), 1u);
            EXPECT_TRUE(store.rebinds.empty());
            EXPECT_FALSE(store.unknown);

            EXPECT_TRUE(p.effects.effectsOf(p.statements[4]).rebinds.count("age"));
        }

        TEST(ProgramEffects, TheBodiesAreKeptAndMappedBackToTheAst)
        {
            Analyzed p("var rows = {x: 0}\n"
                       "var age = 1\n"
                       "fun followed(t)\n{\n    return t.x\n}\n"
                       "fun rebound(t)\n{\n    return t\n}\n"
                       "fun twice()\n{\n    return 1\n}\n"
                       "fun twice()\n{\n    return 2\n}\n"
                       "rebound = followed\n"
                       "age = followed(rows)\n");
            ASSERT_TRUE(p.usable);

            // The value of a function's return expression is one of its kept body, and the one it returns
            const auto function = std::static_pointer_cast<FunctionStatement>(p.statements[2]);
            const auto block = std::static_pointer_cast<BlockStatement>(function->body);
            const auto returned = std::static_pointer_cast<ReturnStatement>(block->statements.front());

            const BodyIR* body = p.effects.bodyOf("followed");
            ASSERT_NE(body, nullptr);

            const auto value = body->valueOf.find(returned->value.get());
            ASSERT_NE(value, body->valueOf.end());
            ASSERT_LT(value->second, body->nodes.size());
            EXPECT_EQ(body->nodes[value->second].op, Op::Field);
            ASSERT_EQ(body->returns.size(), 1u);
            EXPECT_EQ(body->returns[0], value->second);

            // Not followed, it still has its body
            EXPECT_NE(p.effects.bodyOf("rebound"), nullptr);

            // Which definition a call runs is not known; no function of that name
            EXPECT_EQ(p.effects.bodyOf("twice"), nullptr);
            EXPECT_EQ(p.effects.bodyOf("nothing"), nullptr);

            // A statement's, whose assignment is what the program's top level does
            const BodyIR* statement = p.effects.bodyOf(p.statements[7]);
            ASSERT_NE(statement, nullptr);
            ASSERT_EQ(statement->rebinds.size(), 1u);
            EXPECT_EQ(statement->rebinds[0].first, "age");

            EXPECT_EQ(p.effects.bodyOf(p.statements[2]), nullptr);  // A function's is by its name
            EXPECT_EQ(p.effects.bodyOf(parsed("var other = 1\n")[0]), nullptr);
            EXPECT_EQ(p.effects.bodyOf(StatementPtr()), nullptr);
        }

        // ---- classes ---------------------------------------------------------------------------

        namespace
        {
            const std::string box = "class Box\n{\n    init(t)\n    {\n        this.t = t\n    }\n    clear()\n    {\n        this.t.n = 0\n    }\n    size()\n    {\n        return 1\n    }\n}\n";
        }

        TEST(ProgramEffects, APlainClassIsFollowed)
        {
            Analyzed p(box + "var x = {n: 1}\nvar b = Box({n: 2})\nb.size()\n");
            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_TRUE(p.consts().count("x"));
        }

        TEST(ProgramEffects, AMethodNeverCalledStillWrites)
        {
            Analyzed p("var rows = {n: 1}\nclass Box\n{\n    clear()\n    {\n        rows.n = 0\n    }\n}\n");
            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.consts().count("rows"));
        }

        TEST(ProgramEffects, InitRunsWhenTheClassIsCalled)
        {
            Analyzed p("var rows = {n: 1}\nclass Box\n{\n    init()\n    {\n        rows.n = 0\n    }\n}\nvar b = Box()\n");
            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.consts().count("rows"));
        }

        TEST(ProgramEffects, WhatAnObjectHoldsIsWrittenThroughIt)
        {
            Analyzed p(box + "var rows = {n: 1}\nvar b = Box(rows)\nb.clear()\n");
            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.consts().count("rows"));
        }

        TEST(ProgramEffects, WhatAnObjectHoldsIsWrittenThroughAFunction)
        {
            Analyzed p(box + "var rows = {n: 1}\nfun go(o)\n{\n    o.clear()\n}\nvar b = Box(rows)\ngo(b)\n");
            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.consts().count("rows"));
        }

        TEST(ProgramEffects, EveryMethodOfTheNameMayRun)
        {
            Analyzed p("var rows = {n: 1}\n"
                       "class A\n{\n    go()\n    {\n        return 1\n    }\n}\n"
                       "class B\n{\n    init(t)\n    {\n        this.t = t\n    }\n    go()\n    {\n        this.t.n = 0\n    }\n}\n"
                       "fun run(o)\n{\n    o.go()\n}\n"
                       "run(A())\nrun(B(rows))\n");

            EXPECT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.consts().count("rows"));
        }

        TEST(ProgramEffects, ACallThatMayRunOtherCodeIsNotFollowed)
        {
            const std::vector<std::string> sources = {
                // A field of a method's name may hold anything
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nvar t = {}\nt.go = 1\nvar x = 1\n",
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nvar t = {go: 1}\nvar x = 1\n",
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nvar t = {}\nt[\"go\"] = 1\nvar x = 1\n",

                // A function in a field is what a call of a method would run
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nfun f()\n{\n    return 2\n}\nvar k = \"g\" + \"o\"\nvar t = {}\nt[k] = f\nt.go()\nvar x = 1\n",

                // A metamethod set by hand
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nvar b = Box()\nb.__get = 1\nvar x = 1\n",
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nvar b = Box()\nb[\"__get\"] = 1\nvar x = 1\n",

                // Not a class a name can tell
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nBox = 1\nvar x = 1\n",
                "class Box\n{\n    go()\n    {\n        return 1\n    }\n}\nclass Box\n{\n    go()\n    {\n        return 2\n    }\n}\nvar x = 1\n",
                "fun f()\n{\n    class Box\n    {\n        go()\n        {\n            return 1\n        }\n    }\n}\nvar x = 1\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(source);
                EXPECT_FALSE(p.usable) << source;
                EXPECT_FALSE(p.effects.refusal().empty()) << source;
            }
        }

        TEST(ProgramEffects, NoBodiesWhenNothingIsUsable)
        {
            Analyzed p("fun f()\n{\n    return 1\n}\nclass Box\n{\n    __next()\n    {\n        return 1\n    }\n}\n");
            EXPECT_FALSE(p.usable);
            EXPECT_EQ(p.effects.bodyOf("f"), nullptr);
            EXPECT_EQ(p.effects.bodyOf(p.statements[0]), nullptr);
        }

        TEST(ValueKinds, OnlyNoneAndPlainAreValueOnly)
        {
            Locations l;
            EXPECT_TRUE(l.isValueOnly(l.noneValue()));
            EXPECT_TRUE(l.isValueOnly(l.plainValue()));
            EXPECT_FALSE(l.isValueOnly(l.global("g")));
            EXPECT_FALSE(l.isValueOnly(l.unknown()));
            EXPECT_EQ(l.text(l.noneValue()), "none");
            EXPECT_EQ(l.text(l.plainValue()), "plain");

            // A value is no object: it shares nothing with a location, the unknown included
            EXPECT_FALSE(l.overlaps(l.unknown(), l.noneValue()));
            EXPECT_FALSE(l.overlaps(l.plainValue(), l.plainValue()));
            EXPECT_FALSE(l.within(l.noneValue(), l.noneValue()));
        }

        TEST(ValueKinds, AConstantIsPlainOrNone)
        {
            Analyzed p("var a = 1\nvar b = none\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* a = p.effects.bodyOf(p.statements[0]);
            const BodyIR* b = p.effects.bodyOf(p.statements[1]);
            ASSERT_NE(a, nullptr);
            ASSERT_NE(b, nullptr);
            ASSERT_EQ(a->defines.size(), 1u);
            ASSERT_EQ(b->defines.size(), 1u);

            EXPECT_EQ(p.effects.valueTexts(*a, a->defines[0].second), Texts{"plain"});
            EXPECT_EQ(p.effects.valueTexts(*b, b->defines[0].second), Texts{"none"});
        }

        TEST(ValueKinds, AListReadMayBeNone)
        {
            Analyzed p("var t = [1, 2]\nvar x = t[0]\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* x = p.effects.bodyOf(p.statements[1]);
            ASSERT_NE(x, nullptr);
            ASSERT_EQ(x->defines.size(), 1u);

            // The entries' location as the evaluator found it, and none: the entry may be absent
            const Texts texts = p.effects.valueTexts(*x, x->defines[0].second);
            EXPECT_TRUE(holds(texts, "none"));
            EXPECT_TRUE(std::any_of(texts.begin(), texts.end(), [](const std::string& t) { return t.size() > 2 and t.compare(t.size() - 2, 2, ".*") == 0; }));

            EXPECT_FALSE(holds(p.effects.regionsOf("t"), "none"));
            EXPECT_FALSE(holds(p.effects.regionsOf("x"), "none"));
        }

        TEST(ValueKinds, NoneStoredIsHeld)
        {
            Analyzed p("var t = []\nt.push(none)\nvar x = t[0]\n");
            ASSERT_TRUE(p.usable);
            EXPECT_FALSE(holds(p.effects.writtenTexts(p.statements[1]), "none"));
            EXPECT_FALSE(holds(p.effects.regionsOf("t"), "none"));

            // Stored, it is held where it is stored, apart from the objects
            auto s = summed("fun f(t)\n{\n    push(t, none)\n    t.x = 1\n}\n");
            const Summary& f = s->of("f");
            auto heldAt = [&](const std::vector<Edge>& edges, const std::string& at, const std::string& value)
            {
                return std::any_of(edges.begin(), edges.end(), [&](const Edge& e) { return s->locs.text(e.at) == at and s->locs.text(e.value) == value; });
            };

            EXPECT_TRUE(heldAt(f.valueEdges, "#0.*", "none"));
            EXPECT_TRUE(heldAt(f.valueEdges, "#0.x", "plain"));
            EXPECT_TRUE(f.edges.empty());
            EXPECT_EQ(s->writeTexts("f"), (std::set<std::string>{"#0.*", "#0.x"}));
        }

        TEST(ValueKinds, ALiteralEntryIsAValueEdge)
        {
            Locations locs;
            auto statements = parsed("var t = [none, {a: 1}]\nvar u = {a: 1}\n");
            ASSERT_EQ(statements.size(), 2u);

            const std::map<std::string, Summary> none;
            auto no = [](const std::string&) { return false; };
            const NativeFacts natives(nullptr);

            auto evaluated = [&](const StatementPtr& statement)
            {
                auto ir = buildTopLevel(statement, locs, [](const std::string&) { return true; }, natives);
                return Evaluator(locs, none, no, no, natives).evaluate(ir);
            };

            auto held = [&](const Summary& s)
            {
                std::set<std::string> out;

                for (const auto& e : s.valueEdges)
                    out.insert(locs.text(e.at) + "<-" + locs.text(e.value));

                return out;
            };

            auto writes = [&](const Summary& s)
            {
                std::set<std::string> out;

                for (const auto& w : s.writes)
                    out.insert(locs.text(w.at));

                return out;
            };

            // The list is @0, the table in it @1, u's table @2
            const Summary t = evaluated(statements[0]);
            EXPECT_TRUE(held(t).count("@0.*<-none"));
            EXPECT_TRUE(held(t).count("@1.a<-plain"));
            EXPECT_EQ(writes(t), (std::set<std::string>{"@0.*"}));  // the table stored, as before; no write for a constant

            const Summary u = evaluated(statements[1]);
            EXPECT_EQ(held(u), (std::set<std::string>{"@2.a<-plain"}));
            EXPECT_TRUE(u.writes.empty());
            ASSERT_EQ(u.edges.size(), 1u);  // the define only
            EXPECT_EQ(locs.text(u.edges[0].value), "@2");
        }

        namespace
        {
            using Classes = std::set<std::string>;

            // What the value a top-level statement defines may be
            ast::ProgramEffects::ObjectKinds definedKinds(const Analyzed& p, size_t statement)
            {
                const BodyIR* body = p.effects.bodyOf(p.statements[statement]);

                if (not body or body->defines.size() != 1)
                {
                    ADD_FAILURE() << "statement " << statement << " defines no one value";
                    return {};
                }

                return p.effects.kindsOf(*body, body->defines[0].second);
            }

            // The value of a function's parameter
            ValueId paramValue(const BodyIR& body, uint32_t param)
            {
                for (ValueId v = 0; v < body.nodes.size(); ++v)
                {
                    if (body.nodes[v].op == Op::Param and body.nodes[v].param == param)
                        return v;
                }

                ADD_FAILURE() << "no parameter " << param;
                return 0;
            }

            const std::string pointsSource =
                "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n"
                "fun make(n)\n{\n    var points = []\n    for (var i = 0; i < n; i++)\n        points.push(Point(i, i * 2))\n    return points\n}\n"
                "var points = make(4)\n"
                "var p = points[0]\n";
        }

        TEST(SiteKinds, ASiteSaysWhatMadeIt)
        {
            Locations l;
            int a, b, c, d;
            const LocId instance = l.site(&a, SiteKind::Instance, "P");
            const LocId table = l.site(&b, SiteKind::Table);
            const LocId native = l.site(&c);
            EXPECT_EQ(l.siteKind(instance), SiteKind::Instance);
            EXPECT_EQ(l.siteClass(instance), "P");
            EXPECT_EQ(l.siteKind(table), SiteKind::Table);
            EXPECT_EQ(l.siteClass(table), "");
            EXPECT_EQ(l.siteKind(native), SiteKind::Native);
            EXPECT_EQ(l.siteClass(native), "");

            // Seen again by one that does not know: what made it stays
            EXPECT_EQ(l.site(&a), instance);
            EXPECT_EQ(l.siteKind(instance), SiteKind::Instance);
            EXPECT_EQ(l.siteKind(l.site(&d, SiteKind::List)), SiteKind::List);
        }

        TEST(SiteKinds, AClassCallIsAnInstanceOfItsClass)
        {
            Analyzed p("class P { init() { this.x = 1 } }\nvar p = P()\nvar q = p\n");
            ASSERT_TRUE(p.usable);

            const auto kinds = definedKinds(p, 2);
            EXPECT_TRUE(kinds.surelyInstance);
            EXPECT_FALSE(kinds.mayBeNone);
            EXPECT_EQ(kinds.classes, Classes{"P"});
        }

        TEST(SiteKinds, ATableLiteralIsAnInstance)
        {
            Analyzed p("var t = {a: 1}\n");
            ASSERT_TRUE(p.usable);

            const auto kinds = definedKinds(p, 0);
            EXPECT_TRUE(kinds.surelyInstance);
            EXPECT_EQ(kinds.classes, Classes{"{}"});
        }

        TEST(SiteKinds, AListIsNoInstance)
        {
            Analyzed p("var l = [1]\n");
            ASSERT_TRUE(p.usable);

            const auto kinds = definedKinds(p, 0);
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_TRUE(kinds.classes.empty());
        }

        TEST(SiteKinds, AnElementKeepsItsClassThroughAFunction)
        {
            Analyzed p(pointsSource);
            ASSERT_TRUE(p.usable);

            // The Point is stored in the list only: it goes by `g:points.*`, and is still a Point
            const auto kinds = definedKinds(p, 3);
            EXPECT_FALSE(kinds.surelyInstance);  // the entry may be absent
            EXPECT_TRUE(kinds.mayBeNone);
            EXPECT_EQ(kinds.classes, Classes{"Point"});
        }

        TEST(SiteKinds, AParameterIsNotKnown)
        {
            Analyzed p("fun f(a) { var b = a }\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);

            const auto kinds = p.effects.kindsOf(*f, paramValue(*f, 0));
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_TRUE(kinds.mayBeNone);
            EXPECT_TRUE(kinds.classes.empty());
        }

        TEST(SiteKinds, ThisIsAnInstanceOfItsClass)
        {
            Analyzed p("class P { init() { this.x = 1 }\n get() { var s = this\n return s.x } }\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* get = p.effects.bodyOf("P.get");
            ASSERT_NE(get, nullptr);
            ASSERT_EQ(get->returns.size(), 1u);

            // `s.x` is what is returned: its base is s
            const Node& read = get->nodes[get->returns[0]];
            ASSERT_EQ(read.op, Op::Field);

            const auto kinds = p.effects.kindsOf(*get, read.in[0]);
            EXPECT_TRUE(kinds.surelyInstance);
            EXPECT_FALSE(kinds.mayBeNone);
            EXPECT_EQ(kinds.classes, Classes{"P"});

            // A field of it may be unset
            EXPECT_FALSE(p.effects.kindsOf(*get, get->returns[0]).surelyInstance);
        }

        TEST(SiteKinds, AnAnnotatedListParameterIsNotNone)
        {
            Analyzed p("fun f(b: [[int]]) { var c = b }\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);

            const auto kinds = p.effects.kindsOf(*f, paramValue(*f, 0));
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_FALSE(kinds.mayBeNone);
            EXPECT_TRUE(kinds.classes.empty());
        }

        TEST(SiteKinds, AnAnnotatedTableParameterIsATable)
        {
            Analyzed p("fun f(t: {int}, u: {int}?, v: any) { var c = t }\n");
            ASSERT_TRUE(p.usable);

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);

            const auto t = p.effects.kindsOf(*f, paramValue(*f, 0));
            EXPECT_TRUE(t.surelyInstance);
            EXPECT_EQ(t.classes, Classes{"{}"});

            // `T?` takes none as it is; `any` takes anything
            EXPECT_TRUE(p.effects.kindsOf(*f, paramValue(*f, 1)).mayBeNone);
            EXPECT_FALSE(p.effects.kindsOf(*f, paramValue(*f, 1)).surelyInstance);
            EXPECT_FALSE(p.effects.kindsOf(*f, paramValue(*f, 2)).surelyInstance);
            EXPECT_TRUE(p.effects.kindsOf(*f, paramValue(*f, 2)).mayBeNone);
        }

        TEST(SiteKinds, AGlobalGivenANumberIsNotSurely)
        {
            Analyzed p("class P { init() { this.x = 1 } }\nvar p = P()\np = 1\nvar q = p\n");
            ASSERT_TRUE(p.usable);

            const auto kinds = definedKinds(p, 3);
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_EQ(kinds.classes, Classes{"P"});
        }

        TEST(SiteKinds, NoneStoredInAFieldIsSeenThroughTheHeap)
        {
            // The field read adds none anyway, and t.a is given none
            Analyzed p("class P { init() { this.x = 1 } }\nvar t = {a: P()}\nt.a = none\nvar q = t.a\nvar u = [P(), none]\nvar w = u\nvar n = none\nvar m = n\n");
            ASSERT_TRUE(p.usable);

            const auto q = definedKinds(p, 3);
            EXPECT_FALSE(q.surelyInstance);
            EXPECT_TRUE(q.mayBeNone);
            EXPECT_EQ(q.classes, Classes{"P"});

            const auto w = definedKinds(p, 5);
            EXPECT_FALSE(w.surelyInstance);  // a list
            EXPECT_FALSE(w.mayBeNone);

            // m holds what n holds: none, though no field is read
            EXPECT_TRUE(definedKinds(p, 7).mayBeNone);
        }

        TEST(SiteKinds, AFunctionThatEndsWithoutAReturnGivesNone)
        {
            Analyzed p("class P { init() { this.x = 1 } }\nfun f() { var a = 1 }\nvar p = P()\np = f()\nvar q = p\n");
            ASSERT_TRUE(p.usable);

            const auto kinds = definedKinds(p, 4);
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_TRUE(kinds.mayBeNone);
            EXPECT_EQ(kinds.classes, Classes{"P"});
        }

        TEST(SiteKinds, CodeNotFollowedLeavesNoInstanceProved)
        {
            // The closure is not followed: what it stores into p is seen by no edge
            const std::vector<std::string> sources = {
                "class P { init() { this.x = 1 } }\nvar p = P()\nvar h = fun() { p = none }\nh()\nvar q = p\n",
                "class P { init() { this.x = 1 } }\nclass Q { init() { this.x = 2 } }\nvar p = P()\nvar h = fun() { p = Q() }\nh()\nvar q = p\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(source);
                ASSERT_TRUE(p.usable) << source;

                const auto kinds = definedKinds(p, p.statements.size() - 1);
                EXPECT_FALSE(kinds.surelyInstance) << source;
                EXPECT_TRUE(kinds.mayBeNone) << source;
            }
        }

        TEST(SiteKinds, AnInputOrAnUnknownIsNeverSurely)
        {
            Analyzed p("var a = cfg\nvar b = cfg.x\n");
            ASSERT_TRUE(p.usable);

            EXPECT_FALSE(definedKinds(p, 0).surelyInstance);
            EXPECT_TRUE(definedKinds(p, 0).mayBeNone);
            EXPECT_FALSE(definedKinds(p, 1).surelyInstance);
        }

        // ---- closures --------------------------------------------------------------------------

        namespace
        {
            // The worked example of the instance facts plan: a small version of day 3's loop
            const std::string kPairs =
                "class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n"
                "fun make(n)\n{\n    var points = []\n    for (var i = 0; i < n; i++)\n        points.push(Point(i, i * 2))\n    return points\n}\n\n"
                "class Other\n{\n    init() { var points = [1] ; sort(points, fun(a, b) { return a < b }) }\n}\n\n"
                "var res = 0\n"
                "for (var round : [1, 2])\n{\n    var points = make(4)\n"
                "    for (var i = 0; i < len(points); i++)\n    {\n"
                "        for (var j = 0; j < len(points); j++)\n        {\n"
                "            if (i == j)\n                continue\n"
                "            const p1 = points[i]\n"
                "            const p2 = points[j]\n"
                "            res += p2.x - p1.x + p2.x * p1.y\n"
                "        }\n    }\n}\n"
                "__dprint(res)\n";

            // The value of the last statement of a function's block, a `var`
            ValueId lastVarValue(const Analyzed& p, size_t statement, const BodyIR& body)
            {
                const auto f = std::static_pointer_cast<FunctionStatement>(p.statements[statement]);
                auto statements = std::static_pointer_cast<BlockStatement>(f->body)->statements;

                while (statements.size() > 1)
                    statements.pop();

                const auto v = std::static_pointer_cast<VariableStatement>(statements.front());
                const auto it = body.valueOf.find(v->expr.get());

                if (it == body.valueOf.end())
                {
                    ADD_FAILURE() << "no value for the last var";
                    return 0;
                }

                return it->second;
            }
        }

        TEST(Closures, ASortComparatorThatOnlyReadsKeepsConsts)
        {
            Analyzed p("var t = [3, 1]\nconst k = {a: 1}\nfun f() { sort(t, fun(a, b) { return a < b }) }\nvar u = k\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_TRUE(p.inferred("u"));
        }

        TEST(Closures, AClosureWritingAFieldIsSeen)
        {
            Analyzed p("var t = {a: 1}\nfun f() { var g = fun() { t.a = 2 }\ng() }\nf()\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Texts written = p.effects.writtenTexts(p.statements[2]);
            EXPECT_TRUE(holds(written, "g:t.a"));
            EXPECT_FALSE(holds(written, "?"));
        }

        TEST(Closures, ACapturedLocalAssignedInAClosureIsUnknownAfter)
        {
            Analyzed p("fun f(x) { var p = {a: 1}\nvar g = fun() { p = x }\ng()\nvar q = p }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);
            EXPECT_FALSE(p.effects.kindsOf(*f, lastVarValue(p, 0, *f)).surelyInstance);
        }

        TEST(Closures, AComparatorWritingAnElementTaintsIt)
        {
            Analyzed p("var t = [{a: 1}]\nsort(t, fun(a, b) { a.a = 2\nreturn true })\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Texts written = p.effects.writtenTexts(p.statements[1]);
            EXPECT_TRUE(std::any_of(written.begin(), written.end(), [](const std::string& w) {
                return w.rfind("g:t", 0) == 0 and w.size() > 2 and w.compare(w.size() - 2, 2, ".a") == 0;
            })) << ::testing::PrintToString(written);
        }

        TEST(Closures, WorkedExampleIsUsable)
        {
            Analyzed p(kPairs);
            EXPECT_TRUE(p.usable) << p.effects.refusal();
        }

        TEST(Closures, WhatAClosureCapturesIsWhatTheOuterBodyGivesIt)
        {
            Analyzed p("var t = {a: 1}\nfun f(u) { var g = fun() { u.a = 2 }\ng() }\nf(t)\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Texts written = p.effects.writtenTexts(p.statements[2]);
            EXPECT_TRUE(holds(written, "g:t.a")) << ::testing::PrintToString(written);
            EXPECT_FALSE(holds(written, "?"));
            EXPECT_TRUE(p.effects.summaryOf("f") and not p.effects.summaryOf("f")->unknown);
        }

        TEST(Closures, ASortWithANamedComparatorRunsIt)
        {
            Analyzed p("var t = [{a: 1}]\nfun cmp(a, b) { a.a = 2\nreturn true }\nsort(t, cmp)\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Texts written = p.effects.writtenTexts(p.statements[2]);
            EXPECT_TRUE(holds(written, "g:t.*.a")) << ::testing::PrintToString(written);
            EXPECT_FALSE(holds(written, "?"));

            // In a function: the comparator is summed up before it
            Analyzed inside("var t = [{a: 1}]\nfun a1() { sort(t, zz) }\nfun zz(a, b) { a.a = 2\nreturn true }\na1()\n");
            ASSERT_TRUE(inside.usable) << inside.effects.refusal();

            const Texts called = inside.effects.writtenTexts(inside.statements[3]);
            EXPECT_TRUE(holds(called, "g:t.*.a")) << ::testing::PrintToString(called);
            EXPECT_FALSE(holds(called, "?"));
        }

        TEST(Closures, AComparatorNotKnownWritesAnything)
        {
            Analyzed p("fun f(l, c) { sort(l, c) }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Summary* f = p.effects.summaryOf("f");
            ASSERT_NE(f, nullptr);
            EXPECT_TRUE(f->unknown);

            // The function writes anything, called or not: a statement that calls it writes `?`
            Analyzed called("var t = [1]\nfun f(l, c) { sort(l, c) }\nf(t, 1)\n");
            ASSERT_TRUE(called.usable) << called.effects.refusal();
            EXPECT_TRUE(holds(called.effects.writtenTexts(called.statements[2]), "?"));
        }

        TEST(Closures, ALocalAClosureMadeInALoopAssignsIsUnknownOnTheNextTurn)
        {
            // r is given p at the start of each turn: on the second, p may be what the closure gave it
            Analyzed p("fun f(x) { var p = {a: 1}\nvar r = {b: 1}\nfor (var i = 0; i < 2; i++) { r = p\nvar g = fun() { p = x }\ng() }\nvar s = r }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);
            EXPECT_FALSE(p.effects.kindsOf(*f, lastVarValue(p, 0, *f)).surelyInstance);
        }

        TEST(Closures, ALocalAClosureAssignsIsUnknownOnTheNextTurnThoughTheBodyGivesItAgain)
        {
            // The body gives p a table after the closure is made: on the next turn, g() may have given it x
            Analyzed p("fun f(x) { var p = {a: 1}\nvar r = {b: 1}\nfor (var i = 0; i < 2; i++) { r = p\nvar g = fun() { p = x }\np = {a: 2}\ng() }\nvar s = r }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* f = p.effects.bodyOf("f");
            ASSERT_NE(f, nullptr);
            EXPECT_FALSE(p.effects.kindsOf(*f, lastVarValue(p, 0, *f)).surelyInstance);
        }

        TEST(Closures, AKeyAComparatorStoresIsPlain)
        {
            // sort gives its comparator entries of a list, keys of a table: either, by its specs
            const NativeFacts natives(nullptr);
            const auto given = natives.callArgumentsOf("sort", 1);
            ASSERT_EQ(given.size(), 2u);
            EXPECT_EQ(given[0].first, 0u);
            EXPECT_EQ(given[0].second, Given(GivenEntry | GivenKey));

            // Of a table made here: keys, a string or an int, never one of its entries
            const std::string table =
                "class P { init() { this.x = 1 } }\nvar res = {}\n"
                "fun f() { var t = {a: P(), b: P()}\nsort(t, fun(a, b) { res[a] = a\nreturn true }) }\nf()\nvar q = res.k\n";
            Analyzed p(table);
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const auto kinds = definedKinds(p, 4);
            EXPECT_FALSE(kinds.surelyInstance);
            EXPECT_TRUE(kinds.classes.empty()) << ::testing::PrintToString(kinds.classes);

            // Of a list made here: its entries
            Analyzed list("class P { init() { this.x = 1 } }\nvar res = {}\n"
                          "fun f() { var t = [P(), P()]\nsort(t, fun(a, b) { res[\"k\"] = a\nreturn true }) }\nf()\nvar q = res.k\n");
            ASSERT_TRUE(list.usable) << list.effects.refusal();
            EXPECT_EQ(definedKinds(list, 4).classes, (std::set<std::string>{"P"}));
        }

        // ---- containment -----------------------------------------------------------------------

        namespace
        {
            // The value a `var` of a top-level loop's body is given, by its name
            ValueId loopVarValue(const StatementPtr& loop, const BodyIR& body, const std::string& name)
            {
                StatementPtr block;

                if (loop->kind() == AstKind::ForInStatement)
                    block = std::static_pointer_cast<ForInStatement>(loop)->body;
                else if (loop->kind() == AstKind::ForStatement)
                    block = std::static_pointer_cast<ForStatement>(loop)->body;

                if (not block or block->kind() != AstKind::BlockStatement)
                {
                    ADD_FAILURE() << "no loop block";
                    return 0;
                }

                for (auto statements = std::static_pointer_cast<BlockStatement>(block)->statements; not statements.empty(); statements.pop())
                {
                    const auto& s = statements.front();

                    if (s->kind() != AstKind::VariableStatement or std::static_pointer_cast<VariableStatement>(s)->name.text != name)
                        continue;

                    const auto it = body.valueOf.find(std::static_pointer_cast<VariableStatement>(s)->expr.get());

                    if (it != body.valueOf.end())
                        return it->second;
                }

                ADD_FAILURE() << "no value for `" << name << "`";
                return 0;
            }

            // The one site a value of a body is, as text ("@3")
            std::string siteText(const Analyzed& p, const BodyIR& body, ValueId v)
            {
                const Texts texts = p.effects.valueTexts(body, v);

                if (texts.size() != 1 or texts[0].rfind("@", 0) != 0)
                {
                    ADD_FAILURE() << "not one site: " << ::testing::PrintToString(texts);
                    return "@none";
                }

                return texts[0];
            }

            // A location written is the site's or below it, besides its entries, `@n.*`: a literal whose entries
            // are not constant writes them as it is made
            bool writesUnder(const Texts& written, const std::string& site)
            {
                return std::any_of(written.begin(), written.end(), [&](const std::string& t) {
                    return t != site + ".*" and (t == site or t.rfind(site + ".", 0) == 0);
                });
            }
        }

        TEST(Containment, ALocalListNoUnknownReachesKeepsItsFacts)
        {
            Analyzed p("fun g(f) { f() }\nvar t = 0\nfor (var r : [1]) { var l = [{a: 1}]\nvar e = l[0]\ng(t) }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr& loop = p.statements[2];
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            EXPECT_EQ(p.effects.kindsOf(*body, loopVarValue(loop, *body, "e")).classes, Classes{"{}"});

            // g runs code not followed: it reaches what escaped, not l
            const Texts written = p.effects.writtenTexts(loop);
            EXPECT_TRUE(holds(written, "?"));
            EXPECT_FALSE(writesUnder(written, siteText(p, *body, loopVarValue(loop, *body, "l")))) << ::testing::PrintToString(written);
        }

        TEST(Containment, AListHandedToUnknownCodeIsReached)
        {
            Analyzed p("fun g(f) { f() }\nvar t = 0\nfor (var r : [1]) { var l = [{a: 1}]\nvar e = l[0]\ng(l) }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr& loop = p.statements[2];
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            const Texts written = p.effects.writtenTexts(loop);
            EXPECT_TRUE(writesUnder(written, siteText(p, *body, loopVarValue(loop, *body, "l")))) << ::testing::PrintToString(written);
        }

        TEST(Containment, AGlobalIsReached)
        {
            Analyzed p("var t = [{a: 1}]\nfun h(f) { f() }\nh(0)\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const Texts written = p.effects.writtenTexts(p.statements[2]);
            EXPECT_TRUE(anyStartsWith(written, "g:t.")) << ::testing::PrintToString(written);
        }

        TEST(Containment, ExistingRefusalsUnchanged)
        {
            Analyzed p("var x = {a: 1}\nvar f = none\nf()\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();
            EXPECT_FALSE(p.inferred("x"));
        }

        TEST(Containment, ALocalTableBesideUnknownCodeIsSurelyAnInstance)
        {
            // Code not followed runs in the loop, and could not change what a local holds
            for (const std::string handed : {"t", "o"})
            {
                Analyzed p("fun g(f) { f() }\nvar t = 0\nfor (var r : [1]) { var o = {a: 1}\nvar e = o\ng(" + handed + ") }\n");
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const StatementPtr& loop = p.statements[2];
                const BodyIR* body = p.effects.bodyOf(loop);
                ASSERT_NE(body, nullptr);

                const auto kinds = p.effects.kindsOf(*body, loopVarValue(loop, *body, "e"));
                EXPECT_TRUE(kinds.surelyInstance) << handed;
                EXPECT_FALSE(kinds.mayBeNone) << handed;
            }
        }

        TEST(Containment, WhatAnEscapingClosureCapturesIsReached)
        {
            Analyzed p("for (var r : [1]) { var l = [{a: 1}]\nvar k = fun() { var x = l }\nstash(k) }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* body = p.effects.bodyOf(p.statements[0]);
            ASSERT_NE(body, nullptr);

            const Texts written = p.effects.writtenTexts(p.statements[0]);
            EXPECT_TRUE(holds(written, "?"));
            EXPECT_TRUE(writesUnder(written, siteText(p, *body, loopVarValue(p.statements[0], *body, "l")))) << ::testing::PrintToString(written);

            // Never handed out, it reaches nothing
            Analyzed kept("fun g(f) { f() }\nfor (var r : [1]) { var l = [{a: 1}]\nvar k = fun() { var x = l }\nk()\ng(0) }\n");
            ASSERT_TRUE(kept.usable) << kept.effects.refusal();

            const BodyIR* keptBody = kept.effects.bodyOf(kept.statements[1]);
            ASSERT_NE(keptBody, nullptr);

            const Texts keptWritten = kept.effects.writtenTexts(kept.statements[1]);
            EXPECT_TRUE(holds(keptWritten, "?"));
            EXPECT_FALSE(writesUnder(keptWritten, siteText(kept, *keptBody, loopVarValue(kept.statements[1], *keptBody, "l"))))
                << ::testing::PrintToString(keptWritten);
        }

        TEST(Containment, WhatADprintPrintsIsReached)
        {
            for (const std::string printed : {"l", "0"})
            {
                Analyzed p("for (var r : [1]) { var l = [{a: 1}]\n__dprint(" + printed + ") }\n");
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const BodyIR* body = p.effects.bodyOf(p.statements[0]);
                ASSERT_NE(body, nullptr);

                const Texts written = p.effects.writtenTexts(p.statements[0]);
                EXPECT_TRUE(holds(written, "?"));
                EXPECT_EQ(writesUnder(written, siteText(p, *body, loopVarValue(p.statements[0], *body, "l"))), printed == "l")
                    << ::testing::PrintToString(written);
            }
        }

        TEST(Containment, AnObjectJoinedWithTheUnknownIsReached)
        {
            // m may be l or what code not followed gave: a write through it reaches both
            Analyzed p("fun g(f) { return f() }\nfor (var r : [1]) { var l = [{a: 1}]\nvar m = l\nif (r == 1) m = g(0)\nm[0] = 5 }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* body = p.effects.bodyOf(p.statements[1]);
            ASSERT_NE(body, nullptr);

            const Texts written = p.effects.writtenTexts(p.statements[1]);
            EXPECT_TRUE(writesUnder(written, siteText(p, *body, loopVarValue(p.statements[1], *body, "l")))) << ::testing::PrintToString(written);
        }

        TEST(Containment, AnObjectJoinedWithTheUnknownOnALaterTurnIsReached)
        {
            // m is `?` before a later turn sees the list the loop gives it: a write through it reaches the list
            Analyzed p("fun g(f) { return f() }\nfun h() { var m = g(0)\nfor (var i = 0; i < 2; i++) { m[0] = 5\nm = [1] } }\nh()\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* h = p.effects.bodyOf("h");
            ASSERT_NE(h, nullptr);

            std::vector<std::string> sites;

            for (const auto& n : h->nodes)
            {
                if (n.op == Op::Literal)
                    sites.push_back(n.name);
            }

            ASSERT_EQ(sites.size(), 1u);

            // A list of constant entries: making it writes nothing
            const Texts written = p.effects.writtenTexts(p.statements[2]);
            EXPECT_TRUE(holds(written, "?"));
            EXPECT_TRUE(holds(written, sites[0] + ".*")) << ::testing::PrintToString(written);
        }

        TEST(Containment, WhatALocalAClosureAssignsMayHoldIsReached)
        {
            // After k is made, p is unknown: it may be its own table or q's
            Analyzed p("for (var r : [1]) { var p = {a: 1}\nvar q = {b: 1}\nvar k = fun() { p = q }\nk()\np.a = 2 }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr& loop = p.statements[0];
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            // Tables of constant entries: making them writes nothing
            const Texts written = p.effects.writtenTexts(loop);
            EXPECT_TRUE(holds(written, "?"));
            EXPECT_TRUE(holds(written, siteText(p, *body, loopVarValue(loop, *body, "p")) + ".*")) << ::testing::PrintToString(written);
            EXPECT_TRUE(holds(written, siteText(p, *body, loopVarValue(loop, *body, "q")) + ".*")) << ::testing::PrintToString(written);
        }

        TEST(Containment, AClosureNotFollowedEscapesItsCaptures)
        {
            // No summary of the closure is made: called, or handed to sort, it runs as code not followed, and
            // what it writes through l is `?`
            const std::vector<std::string> sources = {
                "for (var r : [1]) { var l = [1]\nvar k = fun() { l[0] = 2 }\nk() }\n",
                "for (var r : [1]) { var l = [1]\nvar m = [1]\nsort(m, fun(a, b) { l[0] = 2\nreturn true }) }\n",
            };

            for (const auto& source : sources)
            {
                Locations locs;
                auto statements = parsed(source);
                ASSERT_EQ(statements.size(), 1u);

                const std::map<std::string, Summary> none;
                auto no = [](const std::string&) { return false; };
                const NativeFacts natives(nullptr);

                const BodyIR ir = buildTopLevel(statements[0], locs, [](const std::string&) { return true; }, natives);
                const Summary s = Evaluator(locs, none, no, no, natives).evaluate(ir);

                const auto& l = s.valueLocs[loopVarValue(statements[0], ir, "l")];
                ASSERT_EQ(l.size(), 1u) << source;
                EXPECT_TRUE(std::find(s.escapes.begin(), s.escapes.end(), l[0]) != s.escapes.end()) << source;
            }
        }

        TEST(Containment, WhatIsStoredInTheUnknownStaysInWhatEscaped)
        {
            // f(f()) hands `?` to code not followed: `?` is stored in `?`. A list only the loop holds is in no field of it
            Analyzed p("class P { init() { this.x = 1 } }\nfun g(f) { f(f()) }\nvar t = 0\ng(t)\n"
                       "for (var r : [1]) { var l = [P()]\nvar e = l[0]\ne.x = 2 }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr& loop = p.statements[4];
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            const auto kinds = p.effects.kindsOf(*body, loopVarValue(loop, *body, "e"));
            EXPECT_EQ(kinds.classes, Classes{"P"});
            EXPECT_TRUE(kinds.mayBeNone);  // the entry may be absent

            // The write through e is of a P the list holds, nothing that escaped
            const Texts written = p.effects.writtenTexts(loop);
            EXPECT_FALSE(holds(written, "?")) << ::testing::PrintToString(written);
            EXPECT_FALSE(anyStartsWith(written, "g:")) << ::testing::PrintToString(written);
        }

        TEST(Containment, WhatUnknownCodeStoredIsReachableFromAnEscapedObject)
        {
            // Code not followed is given A (put through `?`): it may be in G. The local tables made by mk are not
            // escaped, but the deepest holds G: a write deep below them may reach A
            Analyzed p("class Q { init() { this.q = 1 } }\nfun put(x, v) { x.k = v }\nfun mk(g) { return {a: {b: {c: {d: {e: {f: g}}}}}} }\n"
                       "var h = none\nvar A = Q()\nvar G = {}\nput(h(), A)\n"
                       "for (var r : [1]) { var l = mk(G)\nl.a.b.c.d.e.f.z.y = 1 }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            // The Q is stored in A only: it goes by `g:A`
            const Texts written = p.effects.writtenTexts(p.statements.back());
            EXPECT_FALSE(holds(written, "?")) << ::testing::PrintToString(written);
            EXPECT_TRUE(holds(written, "g:A.*")) << ::testing::PrintToString(written);
        }

        TEST(Containment, ThisOutsideAMethodLeavesNothingContained)
        {
            Analyzed p("for (var r : [1]) { var o = {a: 1}\nvar x = this\nvar e = o }\n");
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr& loop = p.statements[0];
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            EXPECT_FALSE(p.effects.kindsOf(*body, loopVarValue(loop, *body, "e")).surelyInstance);
        }

        // ---- the counted-loop range fact -------------------------------------------------------

        namespace
        {
            // The value a `var` or a `const` anywhere in a top-level statement is given, by its name
            ValueId namedVarValue(const StatementPtr& statement, const BodyIR& body, const std::string& name)
            {
                ValueId out = NoValue;

                ast::eachStatement(statement, [&](const StatementPtr& s) {
                    if (out != NoValue or s->kind() != AstKind::VariableStatement)
                        return;

                    const auto v = std::static_pointer_cast<VariableStatement>(s);

                    if (v->name.text != name)
                        return;

                    const auto it = body.valueOf.find(v->expr.get());

                    if (it != body.valueOf.end())
                        out = it->second;
                });

                if (out == NoValue)
                    ADD_FAILURE() << "no value for `" << name << "`";

                return out;
            }

            // The source with `what` replaced by `with`, which must be in it
            std::string replaced(std::string source, const std::string& what, const std::string& with)
            {
                const size_t at = source.find(what);

                if (at == std::string::npos)
                {
                    ADD_FAILURE() << "`" << what << "` is not in the source";
                    return source;
                }

                return source.replace(at, what.size(), with);
            }

            // The top-level statements of a source as the analysis is given them: ListMethodsPass runs before it,
            // `xs.push(x)` is `__push(xs, x)`
            std::vector<StatementPtr> compiled(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                ListMethodsPass methods;
                methods.runPass(nullptr, statements);

                std::vector<StatementPtr> out;

                for (const auto& s : ast::listOf(statements))
                {
                    if (s)
                        out.push_back(s);
                }

                return out;
            }

            // kPairs' top-level loop over the rounds
            StatementPtr roundsOf(const Analyzed& p)
            {
                for (const auto& s : p.statements)
                {
                    if (s->kind() == AstKind::ForInStatement)
                        return s;
                }

                ADD_FAILURE() << "no loop over the rounds";
                return p.statements.front();
            }

            // The kinds of a const of kPairs' loop, the source changed as given
            ast::ProgramEffects::ObjectKinds pairsKinds(const std::string& source, const std::string& name)
            {
                Analyzed p(compiled(source));
                EXPECT_TRUE(p.usable) << p.effects.refusal();

                const StatementPtr loop = roundsOf(p);
                const BodyIR* body = p.usable ? p.effects.bodyOf(loop) : nullptr;

                if (not body)
                {
                    ADD_FAILURE() << "no body for the rounds";
                    return {};
                }

                return p.effects.kindsOf(*body, namedVarValue(loop, *body, name));
            }

            const std::string kOuterBody = "    for (var i = 0; i < len(points); i++)\n    {\n";
        }

        TEST(RangeFact, ACountedLoopReadIsAnElement)
        {
            const auto p1 = pairsKinds(kPairs, "p1");
            EXPECT_TRUE(p1.surelyInstance);
            EXPECT_FALSE(p1.mayBeNone);
            EXPECT_EQ(p1.classes, Classes{"Point"});

            // The inner loop's own read
            const auto p2 = pairsKinds(kPairs, "p2");
            EXPECT_TRUE(p2.surelyInstance);
            EXPECT_EQ(p2.classes, Classes{"Point"});
        }

        TEST(RangeFact, AReadOfWhatMayBeAStringIsNoInstance)
        {
            // points is a string in a round: points[i] is then a one-character string, never none, never an instance
            const std::string pick = "fun pick(r)\n{\n    if (r == 1)\n        return make(4)\n    return \"a\"\n}\n\n";
            const std::string source = pick + replaced(kPairs, "    var points = make(4)\n", "    var points = pick(round)\n");

            Analyzed p(compiled(source));
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const StatementPtr loop = roundsOf(p);
            const BodyIR* body = p.effects.bodyOf(loop);
            ASSERT_NE(body, nullptr);

            for (const std::string name : {"p1", "p2"})
            {
                const ValueId read = namedVarValue(loop, *body, name);
                EXPECT_FALSE(p.effects.inRange(*body, read)) << name;
                EXPECT_FALSE(p.effects.kindsOf(*body, read).surelyInstance) << name;
            }
        }

        TEST(RangeFact, TheHoistedLengthCounts)
        {
            const std::string source = replaced(kPairs, kOuterBody, "    var n = len(points)\n    for (var i = 0; i < n; i++)\n    {\n");
            const auto p1 = pairsKinds(source, "p1");
            EXPECT_TRUE(p1.surelyInstance);
            EXPECT_EQ(p1.classes, Classes{"Point"});
        }

        TEST(RangeFact, AHoistedLengthBoundsOnlyWithNothingBetween)
        {
            // n measured, then the list shortened before the loop, or by the turn of an outer loop after it: reads past
            // the end are none
            const std::string head = "class P { init() { this.x = 1 } }\nvar res = 0\n";
            const std::vector<std::string> sources = {
                head + "for (var r : [1])\n{\n    var points = [P(), P()]\n    var n = len(points)\n    points.pop()\n"
                       "    for (var i = 0; i < n; i++)\n    {\n        const p = points[i]\n        res += 1\n    }\n}\n",
                head + "fun f(rounds)\n{\n    var points = [P(), P()]\n    var n = len(points)\n    for (var r : rounds)\n    {\n"
                       "        for (var i = 0; i < n; i++)\n        {\n            const p = points[i]\n            res += 1\n        }\n"
                       "        points.pop()\n    }\n}\nf([1, 2])\n",
            };

            for (const auto& source : sources)
            {
                Analyzed p(compiled(source));
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const bool inFunction = p.effects.bodyOf("f") != nullptr;
                const StatementPtr holder = inFunction ? std::static_pointer_cast<FunctionStatement>(p.statements[2])->body : p.statements[2];
                const BodyIR* body = inFunction ? p.effects.bodyOf("f") : p.effects.bodyOf(p.statements[2]);
                ASSERT_NE(body, nullptr) << source;

                const ValueId read = namedVarValue(holder, *body, "p");
                EXPECT_FALSE(p.effects.inRange(*body, read)) << source;

                const auto kinds = p.effects.kindsOf(*body, read);
                EXPECT_FALSE(kinds.surelyInstance) << source;
                EXPECT_TRUE(kinds.mayBeNone) << source;
            }
        }

        TEST(RangeFact, APushInTheBodyDrops)
        {
            const auto p1 = pairsKinds(replaced(kPairs, kOuterBody, kOuterBody + "        points.push(Point(0, 0))\n"), "p1");
            EXPECT_FALSE(p1.surelyInstance);
            EXPECT_TRUE(p1.mayBeNone);
        }

        TEST(RangeFact, APushInACalledFunctionDrops)
        {
            const std::string source = "fun add(l)\n{\n    l.push(Point(0, 0))\n}\n\n" +
                                       replaced(kPairs, kOuterBody, kOuterBody + "        add(points)\n");
            const auto p1 = pairsKinds(source, "p1");
            EXPECT_FALSE(p1.surelyInstance);
            EXPECT_TRUE(p1.mayBeNone);
        }

        TEST(RangeFact, CodeNotFollowedDropsOnlyWhatEscaped)
        {
            // h runs code not followed in the loop: it may change the length of the list once a global holds it
            for (const bool kept : {false, true})
            {
                const std::string source = "fun h(f)\n{\n    f()\n}\n\nvar keep = none\n\n" +
                                           replaced(kPairs, kOuterBody, std::string(kept ? "    keep = points\n" : "") + kOuterBody + "        h(0)\n");
                Analyzed p(compiled(source));
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const StatementPtr loop = roundsOf(p);
                const BodyIR* body = p.effects.bodyOf(loop);
                ASSERT_NE(body, nullptr);

                const ValueId p1 = namedVarValue(loop, *body, "p1");
                EXPECT_EQ(p.effects.inRange(*body, p1), not kept) << kept;
                EXPECT_EQ(p.effects.kindsOf(*body, p1).surelyInstance, not kept) << kept;
            }
        }

        TEST(RangeFact, AWriteIntoAnObjectNotMadeLeavesWhatEscapedNotProved)
        {
            // poke's write may be into a component's proxy: its setter may send an event whose listeners write what
            // escaped, as code not followed does. A list a global holds escaped, a local one did not
            auto source = [](bool kept, bool poked) {
                return std::string("class Point\n{\n    init(x, y)\n    {\n        this.x = x\n        this.y = y\n    }\n}\n\n") +
                       (poked ? "fun poke(c)\n{\n    c.y = 5\n}\n\n" : "") + "var keep = none\nvar res = 0\n"
                       "for (var r : [1])\n{\n    var points = [Point(1, 2), Point(3, 4)]\n" + (kept ? "    keep = points\n" : "") +
                       "    for (var i = 0; i < len(points); i++)\n    {\n        const e = points[i]\n        res += e.x\n    }\n}\n" +
                       (poked ? "poke(Point(0, 0))\n" : "");
            };

            for (const bool kept : {false, true})
            {
                for (const bool poked : {false, true})
                {
                    Analyzed p(compiled(source(kept, poked)));
                    ASSERT_TRUE(p.usable) << p.effects.refusal();

                    const StatementPtr loop = roundsOf(p);
                    const BodyIR* body = p.effects.bodyOf(loop);
                    ASSERT_NE(body, nullptr);

                    const auto kinds = p.effects.kindsOf(*body, namedVarValue(loop, *body, "e"));
                    EXPECT_EQ(kinds.surelyInstance, not (kept and poked)) << kept << poked;

                    if (not (kept and poked))
                        EXPECT_EQ(kinds.classes, Classes{"Point"}) << kept << poked;
                }
            }
        }

        TEST(RangeFact, AWriteIntoAnObjectNotMadeInTheLoopDropsWhatEscaped)
        {
            // An input written in the loop: its setter's listeners may change the length of a list that escaped
            for (const bool kept : {false, true})
            {
                const std::string source = "var keep = none\n\n" +
                                           replaced(kPairs, kOuterBody, std::string(kept ? "    keep = points\n" : "") + kOuterBody + "        cfg.y = 5\n");
                Analyzed p(compiled(source));
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const StatementPtr loop = roundsOf(p);
                const BodyIR* body = p.effects.bodyOf(loop);
                ASSERT_NE(body, nullptr);

                EXPECT_EQ(p.effects.inRange(*body, namedVarValue(loop, *body, "p1")), not kept) << kept;
            }

            // A parameter written in the loop, of a function whose list escaped
            Analyzed p(compiled("class P { init() { this.x = 1 } }\nvar keep = none\n"
                                "fun scan(c)\n{\n    var points = [P(), P()]\n    keep = points\n    var res = 0\n"
                                "    for (var i = 0; i < len(points); i++)\n    {\n        const e = points[i]\n        c.y = 5\n        res += e.x\n    }\n"
                                "    return res\n}\nscan(P())\n"));
            ASSERT_TRUE(p.usable) << p.effects.refusal();

            const BodyIR* body = p.effects.bodyOf("scan");
            ASSERT_NE(body, nullptr);

            StatementPtr holder;

            for (const auto& s : p.statements)
            {
                if (s->kind() == AstKind::FunctionStatement)
                    holder = std::static_pointer_cast<FunctionStatement>(s)->body;
            }

            ASSERT_NE(holder, nullptr);
            EXPECT_FALSE(p.effects.inRange(*body, namedVarValue(holder, *body, "e")));
        }

        TEST(RangeFact, AnIndexAssignedInTheBodyDrops)
        {
            const auto p1 = pairsKinds(replaced(kPairs, kOuterBody, kOuterBody + "        i += 1\n"), "p1");
            EXPECT_FALSE(p1.surelyInstance);
            EXPECT_TRUE(p1.mayBeNone);
        }

        TEST(RangeFact, AWhileLoopHasNone)
        {
            std::string source = replaced(kPairs, kOuterBody, "    var i = 0\n    while (i < len(points))\n    {\n        i++\n");
            const auto p1 = pairsKinds(source, "p1");
            EXPECT_FALSE(p1.surelyInstance);
            EXPECT_TRUE(p1.mayBeNone);
        }

        TEST(RangeFact, AStartOtherThanZeroHasNone)
        {
            const auto p1 = pairsKinds(replaced(kPairs, kOuterBody, "    for (var i = 1; i < len(points); i++)\n    {\n"), "p1");
            EXPECT_FALSE(p1.surelyInstance);
        }

        TEST(RangeFact, NoneCarriedFromAnotherListIsStillNone)
        {
            // t's entries are what u held, none among them: a read of t in range may still be none. A list copy
            // makes is a native's (it may be a table): no read of it is in range
            for (const std::string fill : {"var t = copy(u)\n", "var t = []\n    t.push(u[0])\n"})
            {
                const std::string source = "class P { init() { this.x = 1 } }\nvar res = 0\n"
                                           "for (var r : [1])\n{\n    var u = [none, P()]\n    " + fill +
                                           "    for (var i = 0; i < len(t); i++)\n    {\n        const e = t[i]\n        res += 1\n    }\n}\n";
                Analyzed p(compiled(source));
                ASSERT_TRUE(p.usable) << p.effects.refusal();

                const StatementPtr& loop = p.statements[2];
                const BodyIR* body = p.effects.bodyOf(loop);
                ASSERT_NE(body, nullptr);

                const ValueId e = namedVarValue(loop, *body, "e");
                EXPECT_EQ(p.effects.inRange(*body, e), fill.find("copy") == std::string::npos) << fill;

                const auto kinds = p.effects.kindsOf(*body, e);
                EXPECT_FALSE(kinds.surelyInstance) << fill;
                EXPECT_TRUE(kinds.mayBeNone) << fill;
            }
        }

        // ---- the facts marked on the AST -------------------------------------------------------

        namespace
        {
            std::queue<StatementPtr> parsedQueue(const std::string& source)
            {
                Lexer lexer;
                lexer.readFromText(source);

                Parser parser(lexer.getTokens());
                auto statements = parser.parse();

                EXPECT_FALSE(parser.hasError()) << "test source failed to parse";

                return statements;
            }

            std::vector<StatementPtr> nonEmpty(std::queue<StatementPtr> statements)
            {
                std::vector<StatementPtr> out;

                for (const auto& s : ast::listOf(statements))
                {
                    if (s)
                        out.push_back(s);
                }

                return out;
            }

            // A source through ListMethodsPass and ProgramConstsPass, as a compile with no file runs them
            std::vector<StatementPtr> marked(const std::string& source, bool everything = true)
            {
                auto statements = parsedQueue(source);

                ListMethodsPass methods;
                methods.runPass(nullptr, statements);

                ProgramConstsPass consts(everything);
                consts.runPass(nullptr, statements);

                return nonEmpty(statements);
            }

            // Every expression of a kind in the statements, functions and kept fills included, in walk order
            template <typename T>
            std::vector<std::shared_ptr<T>> allOf(const std::vector<StatementPtr>& statements, AstKind kind)
            {
                std::vector<std::shared_ptr<T>> out;

                for (const auto& s : statements)
                {
                    ast::eachExpr(s, [&](const ExprPtr& e) {
                        if (e->kind() == kind)
                            out.push_back(std::static_pointer_cast<T>(e));
                    }, true, ast::KeptFills::Walk);
                }

                return out;
            }

            // A field read as written, `p1.x`; `?` for an object that is no name
            std::string readText(const Get& g)
            {
                const bool named = g.object and g.object->kind() == AstKind::Var;
                return (named ? std::static_pointer_cast<Var>(g.object)->name.text : "?") + "." + g.name.text;
            }

            // The call of a name among the statements, nullptr when there is none
            std::shared_ptr<CallExpression> callOf(const std::vector<StatementPtr>& statements, const std::string& name)
            {
                for (const auto& c : allOf<CallExpression>(statements, AstKind::CallExpression))
                {
                    if (c->caller and c->caller->kind() == AstKind::Var and std::static_pointer_cast<Var>(c->caller)->name.text == name)
                        return c;
                }

                ADD_FAILURE() << "no call of `" << name << "`";
                return nullptr;
            }

            // Whether any expression of the statements carries a mark
            bool anyMarked(const std::vector<StatementPtr>& statements)
            {
                bool any = false;

                for (const auto& s : statements)
                {
                    ast::eachExpr(s, [&](const ExprPtr& e) {
                        switch (e->kind())
                        {
                            case AstKind::Get: any = any or std::static_pointer_cast<Get>(e)->instanceClasses != nullptr; break;
                            case AstKind::IndexGet: any = any or std::static_pointer_cast<IndexGet>(e)->inRange; break;
                            case AstKind::Set: any = any or std::static_pointer_cast<Set>(e)->targetClasses != nullptr; break;
                            case AstKind::IndexSet: any = any or std::static_pointer_cast<IndexSet>(e)->targetClasses != nullptr; break;
                            case AstKind::CallExpression: any = any or std::static_pointer_cast<CallExpression>(e)->fieldWrites != nullptr; break;
                            default: break;
                        }
                    }, true, ast::KeptFills::Walk);
                }

                return any;
            }

            std::atomic<uint64_t> markDirs{0};

            // A script importing `m`, passed as a compile does: the script at depth 1, then the module from a parse of its
            // own, of `compiled`, at depth 2. The module's statements after ProgramConstsPass
            std::vector<StatementPtr> moduleMarked(const std::string& module, const std::string& compiled)
            {
                namespace fs = std::filesystem;
                const fs::path dir = fs::temp_directory_path() / ("pg_marks_module_" + std::to_string(markDirs.fetch_add(1)));
                fs::remove_all(dir);
                fs::create_directories(dir);

                const std::string script = "import m\nvar out = 1\n";

                std::ofstream((dir / "main.pg").string()) << script;
                std::ofstream((dir / "m.pg").string()) << module;

                // The engine's natives registered: the analysis knows a native by its VM's specs
                EntitySystem ecs;
                VM vm;
                ecs.setupVm(vm);
                ListMethodsPass methods;
                ProgramConstsPass consts;
                vm.currentFileName = (dir / "main.pg").string();

                auto statements = parsedQueue(script);
                vm.astCompileDepth = 1;
                methods.runPass(&vm, statements);
                consts.runPass(&vm, statements);

                auto own = parsedQueue(compiled);
                vm.astCompileDepth = 2;
                methods.runPass(&vm, own);
                consts.runPass(&vm, own);
                vm.astCompileDepth = 0;

                std::error_code ec;
                fs::remove_all(dir, ec);

                return nonEmpty(own);
            }

            const std::string kMarkedModule = "class P\n{\n    init() { this.x = 0 }\n}\nvar a = P()\nvar r = a.x\n";
        }

        TEST(Marks, AFieldReadOfAnElementIsMarked)
        {
            const auto statements = marked(kPairs);
            std::map<std::string, size_t> seen;

            for (const auto& g : allOf<Get>(statements, AstKind::Get))
            {
                const std::string text = readText(*g);

                if (text != "p1.x" and text != "p1.y" and text != "p2.x")
                    continue;

                ++seen[text];
                ASSERT_NE(g->instanceClasses, nullptr) << text;
                EXPECT_EQ(*g->instanceClasses, Classes{"Point"}) << text;
            }

            EXPECT_EQ(seen["p1.x"], 1u);
            EXPECT_EQ(seen["p1.y"], 1u);
            EXPECT_EQ(seen["p2.x"], 2u);

            // points[i] and points[j], each read of its counted loop
            const auto reads = allOf<IndexGet>(statements, AstKind::IndexGet);
            EXPECT_EQ(std::count_if(reads.begin(), reads.end(), [](const std::shared_ptr<IndexGet>& g) { return g->inRange; }), 2);

            // make(4) writes the entries of the list it made, and through Point's init the fields of each Point
            const auto make = callOf(statements, "make");
            ASSERT_NE(make, nullptr);
            ASSERT_NE(make->fieldWrites, nullptr);

            std::set<std::string> written;

            for (const auto& w : *make->fieldWrites)
                written.insert(w.className + "." + w.field);

            EXPECT_EQ(written, (std::set<std::string>{"{}.*", "Point.x", "Point.y"}));
        }

        TEST(Marks, ACallMarksItsFieldWrites)
        {
            const auto statements = marked("class P { init() { this.x = 0 } }\nfun bump(p) { p.x = 1 }\nvar a = P()\nbump(a)\n");

            const auto bump = callOf(statements, "bump");
            ASSERT_NE(bump, nullptr);
            ASSERT_NE(bump->fieldWrites, nullptr);
            ASSERT_EQ(bump->fieldWrites->size(), 1u);
            EXPECT_EQ(bump->fieldWrites->front().className, "P");
            EXPECT_EQ(bump->fieldWrites->front().field, "x");

            // A parameter may be any object; `this` is an instance of its method's class
            for (const auto& s : allOf<Set>(statements, AstKind::Set))
            {
                if (s->object->kind() == AstKind::This)
                {
                    ASSERT_NE(s->targetClasses, nullptr);
                    EXPECT_EQ(*s->targetClasses, Classes{"P"});
                }
                else
                    EXPECT_EQ(s->targetClasses, nullptr);
            }
        }

        TEST(Marks, AConstructorWritesOnlyItsNewObject)
        {
            const auto statements = marked("class P { init() { this.x = 0\nthis.y = {}\nthis.y.z = 1 } }\nvar a = P()\n");

            // `this.x` is a field of the object the call made, which nothing held before it; `this.y.z` may not be
            const auto made = callOf(statements, "P");
            ASSERT_NE(made, nullptr);
            ASSERT_NE(made->fieldWrites, nullptr);

            std::set<std::string> written;

            for (const auto& w : *made->fieldWrites)
                written.insert(w.className + "." + w.field);

            EXPECT_EQ(written, (std::set<std::string>{"{}.z"}));
        }

        TEST(Marks, AConstructorHandedAnObjectOfItsOwnSiteWritesIt)
        {
            // Each turn's P(a) is handed what the last turn's made: the same site, an object that was there before
            const auto statements = marked("class P { init(prev) { this.x = 0\nif (prev != none) prev.x = 1 } }\n"
                                           "fun f()\n{\n    var a = none\n    for (var i = 0; i < 3; i++)\n        a = P(a)\n    return a\n}\n");

            const auto made = callOf(statements, "P");
            ASSERT_NE(made, nullptr);
            ASSERT_NE(made->fieldWrites, nullptr);

            std::set<std::string> written;

            for (const auto& w : *made->fieldWrites)
                written.insert(w.className + "." + w.field);

            EXPECT_EQ(written, (std::set<std::string>{"P.x"}));
        }

        TEST(Marks, AnUnknownCallIsNull)
        {
            const auto statements = marked("var f = none\nf()\nfun g() { return 1 }\ng()\n");

            const auto f = callOf(statements, "f");
            ASSERT_NE(f, nullptr);
            EXPECT_EQ(f->fieldWrites, nullptr);

            // A call known to write nothing
            const auto g = callOf(statements, "g");
            ASSERT_NE(g, nullptr);
            ASSERT_NE(g->fieldWrites, nullptr);
            EXPECT_TRUE(g->fieldWrites->empty());
        }

        TEST(Marks, AWriteIntoANativesObjectMayWriteAnyField)
        {
            // What split made is of no class known: a component's proxy, say, whose setter may run listeners
            const auto statements = marked("fun setY(t) { t.y = 1 }\nvar t = split(\"a,b\", \",\")\nsetY(t)\n");

            const auto call = callOf(statements, "setY");
            ASSERT_NE(call, nullptr);
            ASSERT_NE(call->fieldWrites, nullptr);

            std::set<std::string> written;

            for (const auto& w : *call->fieldWrites)
                written.insert(w.className + "." + w.field);

            EXPECT_EQ(written, (std::set<std::string>{"*.*"}));
        }

        TEST(Marks, NothingBelowO3)
        {
            EXPECT_TRUE(anyMarked(marked(kPairs)));
            EXPECT_FALSE(anyMarked(marked(kPairs, false)));
        }

        TEST(Marks, AModuleThatDoesNotLineUpGetsNoMarks)
        {
            // Its own parse, the same source: marked as the file analyzed
            const auto same = moduleMarked(kMarkedModule, kMarkedModule);
            const auto reads = allOf<Get>(same, AstKind::Get);
            ASSERT_EQ(reads.size(), 1u);
            ASSERT_NE(reads[0]->instanceClasses, nullptr);
            EXPECT_EQ(*reads[0]->instanceClasses, Classes{"P"});

            // One statement more: not that file
            EXPECT_FALSE(anyMarked(moduleMarked(kMarkedModule, kMarkedModule + "var s = 1\n")));

            // The same statements by kind and name, an expression inside one not the same
            EXPECT_FALSE(anyMarked(moduleMarked(kMarkedModule, replaced(kMarkedModule, "var r = a.x\n", "var r = a.x + 0\n"))));

            // As many expressions, one of another kind
            EXPECT_FALSE(anyMarked(moduleMarked(kMarkedModule, replaced(kMarkedModule, "var r = a.x\n", "var r = -a\n"))));
        }

        TEST(Marks, AModuleListMethodsRewroteIsMarked)
        {
            // The file analyzed is the source as written, `l.push(2)`; the module's own parse has `__push(l, 2)`
            const std::string module = kMarkedModule + "fun f()\n{\n    var p = P()\n    var l = [1]\n    l.push(2)\n    return p.x\n}\n";
            const auto own = moduleMarked(module, module);

            ASSERT_NE(callOf(own, "__push"), nullptr);

            bool found = false;

            for (const auto& g : allOf<Get>(own, AstKind::Get))
            {
                if (readText(*g) != "p.x")
                    continue;

                found = true;
                ASSERT_NE(g->instanceClasses, nullptr);
                EXPECT_EQ(*g->instanceClasses, Classes{"P"});
            }

            EXPECT_TRUE(found);
        }
    }
}
