#include "stdafx.h"

#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/script_errors.h"

namespace
{
    using namespace pg;

    // Collects what reaches the sink, and clears the sink at the end
    struct SinkGuard
    {
        std::vector<std::string> lines;

        SinkGuard()
        {
            setScriptErrorSink([this](const std::string& text) { lines.push_back(text); });
        }

        ~SinkGuard()
        {
            setScriptErrorSink({});
        }

        bool has(const std::string& part) const
        {
            for (const auto& line : lines)
                if (line.find(part) != std::string::npos)
                    return true;

            return false;
        }
    };

    InterpretResult run(const std::string& source)
    {
        auto vm = std::make_unique<VM>();   // The VM's stack is large: keep it off the test's
        return vm->interpretFromText(source);
    }

    TEST(script_error_sink_test, a_syntax_error_reaches_the_sink)
    {
        SinkGuard sink;

        EXPECT_EQ(run("var x = ;"), InterpretResult::COMPILE_ERROR);

        // The parser's message, then the compile giving up
        EXPECT_TRUE(sink.has("Parser Error"));
        EXPECT_TRUE(sink.has("at line 1"));
    }

    TEST(script_error_sink_test, a_runtime_error_reaches_the_sink_with_where_it_stopped)
    {
        SinkGuard sink;

        EXPECT_EQ(run("fun f() { return 1 + none }\nf()"), InterpretResult::RUNTIME_ERROR);

        EXPECT_TRUE(sink.has("Cannot convert a none value"));
        EXPECT_TRUE(sink.has("[line 1] in f"));
        EXPECT_TRUE(sink.has("[line 2] in <script"));
    }

    TEST(script_error_sink_test, nothing_without_a_sink)
    {
        setScriptErrorSink({});

        EXPECT_FALSE(hasScriptErrorSink());
        EXPECT_EQ(run("var x = ;"), InterpretResult::COMPILE_ERROR);
    }

    TEST(script_error_sink_test, a_good_script_reports_nothing)
    {
        SinkGuard sink;

        EXPECT_EQ(run("var x = 1 + 2"), InterpretResult::OK);
        EXPECT_TRUE(sink.lines.empty());
    }
}
