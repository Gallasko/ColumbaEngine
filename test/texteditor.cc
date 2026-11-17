#include "stdafx.h"

#include "gtest/gtest.h"

#include "UI/texteditor/textbuffer.h"
#include "UI/texteditor/wrap.h"
#include "UI/texteditor/markdown.h"
#include "UI/texteditor/search.h"
#include "UI/texteditor/markup.h"

#include "UI/ttftext.h"
#include "ECS/entitysystem.h"
#include "mocklogger.h"
#include "Input/clipboard.h"
#include "Input/input.h"
#include "Input/inputcomponent.h"
#include "UI/texteditor/texteditor.h"
#include "UI/focusable.h"
#include "2D/simple2dobject.h"

#include <SDL2/SDL.h>

namespace pg
{
    namespace test
    {
        using texteditor::TextBuffer;
        using texteditor::TextPos;

        // ---------------------------------------------------------------- TextBuffer: edits

        TEST(TextBuffer, EmptyBufferHasOneEmptyLine)
        {
            TextBuffer b;
            EXPECT_EQ(b.lines().size(), 1u);
            EXPECT_EQ(b.text(), "");
            EXPECT_EQ(b.cursor(), (TextPos{0, 0}));
        }

        TEST(TextBuffer, CrLfBecomesLf)
        {
            TextBuffer b("a\r\nb");
            ASSERT_EQ(b.lines().size(), 2u);
            EXPECT_EQ(b.lines()[0], "a");
            EXPECT_EQ(b.lines()[1], "b");
            EXPECT_EQ(b.text(), "a\nb");
        }

        TEST(TextBuffer, InsertAndNewLine)
        {
            TextBuffer b;
            b.insert("ab");
            b.newLine();
            b.insert("c");
            EXPECT_EQ(b.text(), "ab\nc");
            EXPECT_EQ(b.cursor(), (TextPos{1, 1}));
        }

        TEST(TextBuffer, InsertMultiLineText)
        {
            TextBuffer b("ab");
            b.setCursor({0, 1}, false);
            b.insert("x\ny\nz");
            EXPECT_EQ(b.text(), "ax\ny\nzb");
            EXPECT_EQ(b.cursor(), (TextPos{2, 1}));
        }

        TEST(TextBuffer, BackspaceJoinsLines)
        {
            TextBuffer b("ab\ncd");
            b.setCursor({1, 0}, false);
            b.backspace(false);
            EXPECT_EQ(b.text(), "abcd");
            EXPECT_EQ(b.cursor(), (TextPos{0, 2}));
        }

        TEST(TextBuffer, BackspaceWord)
        {
            TextBuffer b("foo bar  ");
            b.docEnd(false);
            b.backspace(true);
            EXPECT_EQ(b.text(), "foo ");
        }

        TEST(TextBuffer, DeleteAtLineEndJoins)
        {
            TextBuffer b("ab\ncd");
            b.setCursor({0, 2}, false);
            b.del(false);
            EXPECT_EQ(b.text(), "abcd");
            EXPECT_EQ(b.cursor(), (TextPos{0, 2}));
        }

        TEST(TextBuffer, DeleteWord)
        {
            TextBuffer b("foo bar baz");
            b.setCursor({0, 4}, false);
            b.del(true);
            EXPECT_EQ(b.text(), "foo  baz");
        }

        TEST(TextBuffer, Utf8NeverSplit)
        {
            // é (2 bytes), — (3 bytes), 😀 (4 bytes)
            const std::string text = "\xC3\xA9\xE2\x80\x94\xF0\x9F\x98\x80";
            TextBuffer b(text);
            b.right(false, false);
            EXPECT_EQ(b.cursor().column, 2u);
            b.right(false, false);
            EXPECT_EQ(b.cursor().column, 5u);
            b.right(false, false);
            EXPECT_EQ(b.cursor().column, 9u);
            b.backspace(false);
            EXPECT_EQ(b.text(), "\xC3\xA9\xE2\x80\x94");
            b.setCursor({0, 1}, false);
            EXPECT_TRUE(b.cursor().column == 0u or b.cursor().column == 2u);
            b.setCursor({0, 3}, false);
            EXPECT_TRUE(b.cursor().column == 2u or b.cursor().column == 5u);
        }

        TEST(TextBuffer, WordMoves)
        {
            // "foo, bar_baz é"
            TextBuffer b("foo, bar_baz \xC3\xA9");
            b.right(true, false);
            EXPECT_EQ(b.cursor().column, 3u);
            b.right(true, false);
            EXPECT_EQ(b.cursor().column, 12u);
            b.docEnd(false);
            b.left(true, false);
            EXPECT_EQ(b.cursor().column, 13u);
            b.left(true, false);
            EXPECT_EQ(b.cursor().column, 5u);
        }

        TEST(TextBuffer, UpDownKeepColumn)
        {
            TextBuffer b("abcdef\nab\nabcdef");
            b.setCursor({0, 5}, false);
            b.down(false);
            EXPECT_EQ(b.cursor(), (TextPos{1, 2}));
            b.down(false);
            EXPECT_EQ(b.cursor(), (TextPos{2, 5}));
            b.up(false);
            b.up(false);
            EXPECT_EQ(b.cursor(), (TextPos{0, 5}));
        }

        TEST(TextBuffer, LineStartEndAndDocMoves)
        {
            TextBuffer b("abc\ndef");
            b.setCursor({1, 1}, false);
            b.lineStart(false);
            EXPECT_EQ(b.cursor(), (TextPos{1, 0}));
            b.lineEnd(false);
            EXPECT_EQ(b.cursor(), (TextPos{1, 3}));
            b.docStart(false);
            EXPECT_EQ(b.cursor(), (TextPos{0, 0}));
            b.docEnd(false);
            EXPECT_EQ(b.cursor(), (TextPos{1, 3}));
        }

        TEST(TextBuffer, SelectionByShift)
        {
            TextBuffer b("abc");
            b.right(false, true);
            b.right(false, true);
            EXPECT_TRUE(b.hasSelection());
            EXPECT_EQ(b.selectedText(), "ab");
            b.insert("X");
            EXPECT_EQ(b.text(), "Xc");
            EXPECT_FALSE(b.hasSelection());
        }

        TEST(TextBuffer, MoveWithoutShiftClearsSelection)
        {
            TextBuffer b("abc");
            b.right(false, true);
            b.right(false, false);
            EXPECT_FALSE(b.hasSelection());
        }

        TEST(TextBuffer, SelectAllAndDelete)
        {
            TextBuffer b("ab\ncd");
            b.selectAll();
            EXPECT_EQ(b.selectedText(), "ab\ncd");
            b.deleteSelection();
            EXPECT_EQ(b.text(), "");
            EXPECT_EQ(b.lines().size(), 1u);
        }

        TEST(TextBuffer, SelectionAcrossLines)
        {
            TextBuffer b("ab\ncd");
            b.setCursor({0, 1}, false);
            b.setCursor({1, 1}, true);
            EXPECT_EQ(b.selectedText(), "b\nc");
            auto [from, to] = b.selection();
            EXPECT_EQ(from, (TextPos{0, 1}));
            EXPECT_EQ(to, (TextPos{1, 1}));
        }

        TEST(TextBuffer, BackspaceOnSelectionDeletesIt)
        {
            TextBuffer b("hello");
            b.setCursor({0, 1}, false);
            b.setCursor({0, 4}, true);
            b.backspace(false);
            EXPECT_EQ(b.text(), "ho");
            EXPECT_EQ(b.cursor(), (TextPos{0, 1}));
        }

        TEST(TextBuffer, RevisionGrowsOnEdits)
        {
            TextBuffer b("a");
            const size_t r = b.revision();
            b.insert("b");
            EXPECT_GT(b.revision(), r);
            const size_t r2 = b.revision();
            b.right(false, false);
            EXPECT_EQ(b.revision(), r2);
        }

        // ---------------------------------------------------------------- TextBuffer: undo

        namespace
        {
            void typeEach(TextBuffer& b, const std::string& text)
            {
                for (char c : text)
                    b.insert(std::string(1, c));
            }
        }

        TEST(TextBuffer, TypingAWordIsOneUndo)
        {
            TextBuffer b;
            typeEach(b, "hello");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "");
            EXPECT_FALSE(b.undo());
        }

        TEST(TextBuffer, SpaceStartsANewGroup)
        {
            TextBuffer b;
            typeEach(b, "ab cd");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "ab ");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "");
        }

        TEST(TextBuffer, MoveBreaksTheGroup)
        {
            TextBuffer b;
            typeEach(b, "ab");
            b.left(false, false);
            typeEach(b, "c");
            EXPECT_EQ(b.text(), "acb");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "ab");
            EXPECT_EQ(b.cursor(), (TextPos{0, 1}));
        }

        TEST(TextBuffer, PasteManyLinesIsOneUndo)
        {
            TextBuffer b("start");
            b.docEnd(false);
            b.insert("1\n2\n3\n4");
            EXPECT_EQ(b.lines().size(), 4u);
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "start");
            EXPECT_EQ(b.cursor(), (TextPos{0, 5}));
        }

        TEST(TextBuffer, ReplaceSelectionThenUndo)
        {
            TextBuffer b("hello");
            b.selectAll();
            b.insert("X");
            EXPECT_EQ(b.text(), "X");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "hello");
            EXPECT_EQ(b.selectedText(), "hello");
        }

        TEST(TextBuffer, CutThenUndo)
        {
            TextBuffer b("hello");
            b.setCursor({0, 1}, false);
            b.setCursor({0, 4}, true);
            b.deleteSelection();
            EXPECT_EQ(b.text(), "ho");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "hello");
        }

        TEST(TextBuffer, RedoAfterUndo)
        {
            TextBuffer b;
            typeEach(b, "ab");
            b.undo();
            EXPECT_TRUE(b.redo());
            EXPECT_EQ(b.text(), "ab");
            EXPECT_EQ(b.cursor(), (TextPos{0, 2}));
            b.undo();
            b.insert("z");
            EXPECT_FALSE(b.redo());
        }

        TEST(TextBuffer, BackspacesGroupTogether)
        {
            TextBuffer b("abcd");
            b.docEnd(false);
            b.backspace(false);
            b.backspace(false);
            EXPECT_EQ(b.text(), "ab");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "abcd");
        }

        TEST(TextBuffer, BreakUndoGroupSplits)
        {
            TextBuffer b;
            typeEach(b, "ab");
            b.breakUndoGroup();
            typeEach(b, "c");
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.text(), "ab");
        }

        TEST(TextBuffer, SetTextClearsHistory)
        {
            TextBuffer b;
            typeEach(b, "ab");
            b.setText("new");
            EXPECT_FALSE(b.undo());
            EXPECT_EQ(b.text(), "new");
        }

        // ---------------------------------------------------------------- Wrapping

        namespace
        {
            // 10 px a byte, counting its calls
            struct FixedMeasure
            {
                size_t calls = 0;
                texteditor::MeasureFn fn()
                {
                    return [this](const std::string& s) { ++calls; return static_cast<float>(s.size()) * 10.0f; };
                }
            };

            std::vector<std::string> piecesOf(const texteditor::WrapLayout& w, const std::vector<std::string>& lines)
            {
                std::vector<std::string> out;
                for (const auto& v : w.visual())
                    out.push_back(lines[v.line].substr(v.start, v.end - v.start));
                return out;
            }
        }

        TEST(Wrap, ShortLinesDoNotWrap)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"abc", "de"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 100, m.fn());
            EXPECT_EQ(w.visual().size(), 2u);
        }

        TEST(Wrap, WrapsAtLastSpace)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"aaa bbb ccc"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 65, m.fn());
            EXPECT_EQ(piecesOf(w, lines), (std::vector<std::string>{"aaa ", "bbb ", "ccc"}));
        }

        TEST(Wrap, LongWordBreaksAnywhere)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"https://example.com/a/very/long/path"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 100, m.fn());
            std::string joined;
            for (const auto& piece : piecesOf(w, lines))
            {
                EXPECT_LE(piece.size(), 10u);
                EXPECT_GE(piece.size(), 1u);
                joined += piece;
            }
            EXPECT_EQ(joined, lines[0]);
        }

        TEST(Wrap, Utf8WrapPoint)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 50, m.fn());
            for (const auto& v : w.visual())
            {
                EXPECT_EQ(v.start % 2, 0u);
                EXPECT_EQ(v.end % 2, 0u);
            }
            EXPECT_EQ(w.visual().size(), 3u);
        }

        TEST(Wrap, EmptyLineIsOneVisualLine)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"a", "", "b"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 100, m.fn());
            ASSERT_EQ(w.visual().size(), 3u);
            EXPECT_EQ(w.visual()[1].line, 1u);
            EXPECT_EQ(w.visual()[1].start, 0u);
            EXPECT_EQ(w.visual()[1].end, 0u);
        }

        TEST(Wrap, XAndPosRoundTrip)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"aaa bbb ccc ddd", "", "x\xC3\xA9y zz"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 65, m.fn());
            TextBuffer b("aaa bbb ccc ddd\n\nx\xC3\xA9y zz");
            for (size_t l = 0; l < lines.size(); ++l)
            {
                size_t c = 0;
                while (true)
                {
                    TextPos p{l, c};
                    const size_t vi = w.visualOf(p);
                    const float x = w.xOf(p, lines, m.fn());
                    EXPECT_EQ(w.posAt(vi, x, lines, m.fn()), p) << "line " << l << " column " << c;
                    if (c >= lines[l].size())
                        break;
                    c = b.nextBoundary(l, c);
                }
            }
        }

        TEST(Wrap, CacheSkipsUnchangedLines)
        {
            FixedMeasure m;
            std::vector<std::string> lines{"aaa bbb ccc", "ddd eee fff", "ggg"};
            texteditor::WrapLayout w;
            w.rebuild(lines, 65, m.fn());
            lines[1] = "changed text here";
            FixedMeasure second;
            w.rebuild(lines, 65, second.fn());
            FixedMeasure third;
            texteditor::WrapLayout fresh;
            std::vector<std::string> only{"changed text here"};
            fresh.rebuild(only, 65, third.fn());
            EXPECT_EQ(second.calls, third.calls);
        }

        // ---------------------------------------------------------------- Markdown

        namespace
        {
            using texteditor::SpanKind;

            SpanKind kindAt(const std::vector<texteditor::Span>& spans, size_t byte)
            {
                for (const auto& s : spans)
                    if (byte >= s.start and byte < s.end)
                        return s.kind;
                return SpanKind::Plain;
            }

            bool onlyKind(const std::vector<texteditor::Span>& spans, SpanKind kind)
            {
                for (const auto& s : spans)
                    if (s.kind != kind)
                        return false;
                return not spans.empty();
            }
        }

        TEST(Markdown, HeadingLine)
        {
            auto spans = texteditor::markdownSpans({"## Two kinds"});
            ASSERT_EQ(spans.size(), 1u);
            EXPECT_TRUE(onlyKind(spans[0], SpanKind::Heading));
            EXPECT_EQ(spans[0].back().end, 12u);
        }

        TEST(Markdown, FenceAndCodeBlock)
        {
            auto spans = texteditor::markdownSpans({"text", "```cpp", "int a; // **not bold**", "```", "after"});
            EXPECT_TRUE(onlyKind(spans[0], SpanKind::Plain));
            EXPECT_TRUE(onlyKind(spans[1], SpanKind::Fence));
            EXPECT_TRUE(onlyKind(spans[2], SpanKind::CodeBlock));
            EXPECT_TRUE(onlyKind(spans[3], SpanKind::Fence));
            EXPECT_TRUE(onlyKind(spans[4], SpanKind::Plain));
        }

        TEST(Markdown, UnclosedFenceRunsToEnd)
        {
            auto open = texteditor::markdownSpans({"```", "a", "b"});
            EXPECT_TRUE(onlyKind(open[1], SpanKind::CodeBlock));
            EXPECT_TRUE(onlyKind(open[2], SpanKind::CodeBlock));
            auto closed = texteditor::markdownSpans({"```", "a", "b", "```", "*after*"});
            EXPECT_TRUE(onlyKind(closed[3], SpanKind::Fence));
            EXPECT_EQ(kindAt(closed[4], 1), SpanKind::Italic);
        }

        TEST(Markdown, InlineCodeBoldItalicLink)
        {
            // 0123456789012345678901
            // a `x` **b** *c* [d](e)
            auto spans = texteditor::markdownSpans({"a `x` **b** *c* [d](e)"})[0];
            EXPECT_EQ(kindAt(spans, 0), SpanKind::Plain);
            EXPECT_EQ(kindAt(spans, 2), SpanKind::InlineCode);
            EXPECT_EQ(kindAt(spans, 4), SpanKind::InlineCode);
            EXPECT_EQ(kindAt(spans, 6), SpanKind::Bold);
            EXPECT_EQ(kindAt(spans, 10), SpanKind::Bold);
            EXPECT_EQ(kindAt(spans, 12), SpanKind::Italic);
            EXPECT_EQ(kindAt(spans, 14), SpanKind::Italic);
            EXPECT_EQ(kindAt(spans, 16), SpanKind::Link);
            EXPECT_EQ(kindAt(spans, 21), SpanKind::Link);
        }

        TEST(Markdown, UnderscoreInsideWordIsNotItalic)
        {
            auto spans = texteditor::markdownSpans({"snake_case_name"})[0];
            EXPECT_TRUE(onlyKind(spans, SpanKind::Plain));
            auto italic = texteditor::markdownSpans({"an _italic_ word"})[0];
            EXPECT_EQ(kindAt(italic, 4), SpanKind::Italic);
        }

        TEST(Markdown, ListMarkers)
        {
            auto spans = texteditor::markdownSpans({"- a", "  * b", "12. c", "-not a list"});
            EXPECT_EQ(kindAt(spans[0], 0), SpanKind::ListMarker);
            EXPECT_EQ(kindAt(spans[0], 2), SpanKind::Plain);
            EXPECT_EQ(kindAt(spans[1], 2), SpanKind::ListMarker);
            EXPECT_EQ(kindAt(spans[1], 4), SpanKind::Plain);
            EXPECT_EQ(kindAt(spans[2], 0), SpanKind::ListMarker);
            EXPECT_EQ(kindAt(spans[2], 2), SpanKind::ListMarker);
            EXPECT_EQ(kindAt(spans[2], 4), SpanKind::Plain);
            EXPECT_EQ(kindAt(spans[3], 0), SpanKind::Plain);
        }

        TEST(Markdown, WriterMarkers)
        {
            auto spans = texteditor::markdownSpans({"x <!-- visual: chart --> y", "<!-- number: n"});
            EXPECT_EQ(kindAt(spans[0], 0), SpanKind::Plain);
            EXPECT_EQ(kindAt(spans[0], 2), SpanKind::WriterMarker);
            EXPECT_EQ(kindAt(spans[0], 23), SpanKind::WriterMarker);
            EXPECT_EQ(kindAt(spans[0], 25), SpanKind::Plain);
            EXPECT_TRUE(onlyKind(spans[1], SpanKind::WriterMarker));
        }

        TEST(Markdown, SpansCoverTheLine)
        {
            const std::vector<std::string> lines{"a `b` **c d", "[x](y", "_ *", "## h", "", "```", "z"};
            auto all = texteditor::markdownSpans(lines);
            ASSERT_EQ(all.size(), lines.size());
            for (size_t l = 0; l < lines.size(); ++l)
            {
                size_t at = 0;
                for (const auto& s : all[l])
                {
                    EXPECT_EQ(s.start, at) << "line " << l;
                    EXPECT_GT(s.end, s.start) << "line " << l;
                    at = s.end;
                }
                EXPECT_EQ(at, lines[l].size()) << "line " << l;
            }
        }

        // ---------------------------------------------------------------- Search

        TEST(Search, FindAllIgnoresCase)
        {
            const std::vector<std::string> lines{"Foo foo", "FOO"};
            auto matches = texteditor::findAll(lines, "foo");
            ASSERT_EQ(matches.size(), 3u);
            EXPECT_EQ(matches[1].start, 4u);
            EXPECT_EQ(matches[2].line, 1u);
            auto wrapped = texteditor::nextMatch(matches, TextPos{1, 0}, false);
            ASSERT_TRUE(wrapped);
            EXPECT_EQ(wrapped->line, 0u);
            EXPECT_EQ(wrapped->start, 0u);
            auto back = texteditor::nextMatch(matches, TextPos{0, 0}, true);
            ASSERT_TRUE(back);
            EXPECT_EQ(back->line, 1u);
            EXPECT_TRUE(texteditor::findAll(lines, "").empty());
            EXPECT_FALSE(texteditor::nextMatch({}, TextPos{0, 0}, false));
        }

        // ---------------------------------------------------------------- Line markup

        namespace
        {
            texteditor::Rgba colourOf(SpanKind kind)
            {
                return kind == SpanKind::Heading ? texteditor::Rgba{120, 170, 255, 255} : texteditor::Rgba{220, 220, 225, 255};
            }
        }

        TEST(Markup, MarkupColoursSpans)
        {
            const std::string text = "## x";
            auto spans = texteditor::markdownSpans({text})[0];
            const std::string m = texteditor::lineMarkup(text, 0, text.size(), spans, colourOf);
            EXPECT_EQ(m, "\\c{120,170,255,255}## x");
        }

        TEST(Markup, MarkupEscapesBackslashes)
        {
            MockLogger logger;
            EntitySystem ecs;
            MasterRenderer renderer;
            ecs.createSystem<PositionComponentSystem>();
            auto* sys = ecs.createSystem<TTFTextSystem>(&renderer);
            sys->registerFont("fonts/Inter-Regular.ttf", "inter", 16);

            const std::string text = "a\\nb q\\c{1,2,3,4}z end\\";
            auto spans = texteditor::markdownSpans({text})[0];
            const std::string m = texteditor::lineMarkup(text, 0, text.size(), spans, colourOf);
            const TextMetrics drawn = sys->measureText("inter", m);
            EXPECT_EQ(drawn.lineCount, 1);
            // Every visible character is drawn: at least as wide as the text without its backslashes
            const TextMetrics plain = sys->measureText("inter", "anb qc{1,2,3,4}z end");
            EXPECT_GT(drawn.penEnd, plain.penEnd);
        }

        // ---------------------------------------------------------------- Clipboard

        namespace
        {
            struct ClipboardCatcher : public System<Listener<ClipboardText>, StoragePolicy>
            {
                std::vector<ClipboardText> got;
                void onEvent(const ClipboardText& event) override { got.push_back(event); }
            };
        }

        TEST(Clipboard, ClipboardServiceRelays)
        {
            MockLogger logger;
            EntitySystem ecs;
            auto* catcher = ecs.createSystem<ClipboardCatcher>();

            std::string setTo;
            auto fakeGet = [] { return std::string("from the system"); };
            auto fakeSet = [&setTo](const std::string& text) { setTo = text; };

            Clipboard::set("a");
            Clipboard::service(&ecs, fakeGet, fakeSet);
            EXPECT_EQ(setTo, "a");

            Clipboard::requestGet(7);
            Clipboard::service(&ecs, fakeGet, fakeSet);
            ecs.executeOnce();
            ASSERT_EQ(catcher->got.size(), 1u);
            EXPECT_EQ(catcher->got[0].requester, 7u);
            EXPECT_EQ(catcher->got[0].text, "from the system");

            // Nothing queued: nothing done
            setTo = "";
            Clipboard::service(&ecs, fakeGet, fakeSet);
            ecs.executeOnce();
            EXPECT_EQ(setTo, "");
            EXPECT_EQ(catcher->got.size(), 1u);
        }

        // ---------------------------------------------------------------- Review fixes: the model

        TEST(TextBuffer, UndoKeepsOnlyWhatChanged)
        {
            std::string text;
            for (int i = 0; i < 300; ++i)
                text += "a line of fifty bytes, more or less, to fill a doc\n";
            TextBuffer b(text);
            b.setCursor({150, 10}, false);
            for (int w = 0; w < 500; ++w)
                typeEach(b, "ab ");
            // 500 words in a 15 KB text: two whole copies a step would be 15 MB; a step keeps
            // only its line (here one line growing to about 1.5 KB), under 2 MB in all
            EXPECT_LT(b.undoBytes(), 2u * 1024u * 1024u);
            EXPECT_TRUE(b.undo());
            EXPECT_EQ(b.lines().size(), 301u);
        }

        TEST(TextBuffer, UndoHistoryIsCapped)
        {
            TextBuffer b;
            for (int i = 0; i < 1500; ++i)
            {
                typeEach(b, "x");
                b.breakUndoGroup();
            }
            int undone = 0;
            while (b.undo())
                ++undone;
            EXPECT_EQ(undone, 1000);
        }

        TEST(Search, NextMatchInclusive)
        {
            const std::vector<std::string> lines{"foo foo"};
            auto matches = texteditor::findAll(lines, "foo");
            auto strict = texteditor::nextMatch(matches, TextPos{0, 0}, false);
            auto here = texteditor::nextMatch(matches, TextPos{0, 0}, false, true);
            ASSERT_TRUE(strict and here);
            EXPECT_EQ(strict->start, 4u);
            EXPECT_EQ(here->start, 0u);
        }

        TEST(Wrap, FewMeasuresForALongLine)
        {
            FixedMeasure m;
            std::string line;
            for (int i = 0; i < 200; ++i)
                line += "word word ";
            std::vector<std::string> lines{line};
            texteditor::WrapLayout w;
            w.rebuild(lines, 1000, m.fn());
            // 2000 bytes, 100 a visual line: measuring every code point would be about 2000 calls
            EXPECT_LT(m.calls, 600u);
            std::string joined;
            for (const auto& piece : piecesOf(w, lines))
            {
                EXPECT_LE(piece.size(), 100u);
                joined += piece;
            }
            EXPECT_EQ(joined, line);
        }

        // ---------------------------------------------------------------- Review fixes: the widget

        namespace
        {
            struct EditorFixture
            {
                MockLogger<> logger;
                EntitySystem ecs;
                MasterRenderer renderer;
                Input input;

                EditorFixture()
                {
                    ecs.createSystem<PositionComponentSystem>();
                    auto* ttf = ecs.createSystem<TTFTextSystem>(&renderer);
                    ttf->registerFont("fonts/Inter-Regular.ttf", "editor", 16);
                    ecs.createSystem<FocusableSystem>();
                    ecs.createSystem<TextEditorSystem>();
                }

                void run(int passes = 4)
                {
                    for (int i = 0; i < passes; ++i)
                        ecs.executeOnce();
                }

                CompRef<TextEditorComponent> editorOf(_unique_id id)
                {
                    return ecs.getEntity(id)->get<TextEditorComponent>();
                }

                std::string lineText(_unique_id editorId, size_t i)
                {
                    auto editor = editorOf(editorId);
                    if (i >= editor->lineTexts.size())
                        return "";
                    auto ent = ecs.getEntity(editor->lineTexts[i]);
                    return ent and ent->has<TTFText>() ? ent->get<TTFText>()->text : "";
                }
            };
        }

        TEST(TextEditorWidget, UnfocusedEditorDrawsItsText)
        {
            EditorFixture f;
            auto editor = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "hello world");
            f.run(6);
            EXPECT_NE(f.lineText(editor.entity.id, 0).find("hello"), std::string::npos);
        }

        // A line given its own colour is drawn in it whatever its Markdown; the others as before
        TEST(TextEditorWidget, LineColoursOverrideTheSpans)
        {
            EditorFixture f;
            auto editor = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "## old\nnew");
            f.editorOf(editor.entity.id)->lineColours = {texteditor::Rgba{100, 101, 102, 255}};
            f.run(6);
            EXPECT_EQ(f.lineText(editor.entity.id, 0), "\\c{100,101,102,255}## old");
            EXPECT_EQ(f.lineText(editor.entity.id, 1), "\\c{220,220,228,255}new");

            // Changed after it was drawn: drawn again
            f.editorOf(editor.entity.id)->lineColours = {std::nullopt, texteditor::Rgba{1, 2, 3, 255}};
            f.editorOf(editor.entity.id)->needsRefresh = true;
            f.run(4);
            EXPECT_EQ(f.lineText(editor.entity.id, 1), "\\c{1,2,3,255}new");
        }

        // A line given a background is drawn on a band of that colour across the text's width
        TEST(TextEditorWidget, LineBackgroundsDrawABandBehindTheLine)
        {
            EditorFixture f;
            auto editor = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "same\nadded\nsame");
            f.editorOf(editor.entity.id)->lineBackgrounds = {std::nullopt, texteditor::Rgba{10, 60, 20, 255}};
            f.run(6);
            auto e = f.editorOf(editor.entity.id);
            std::vector<std::pair<float, float>> shown;     // y, width of the bands drawn
            for (auto id : e->lineBackgroundRects)
            {
                auto ent = f.ecs.getEntity(id);
                ASSERT_TRUE(ent);
                auto pos = ent->get<PositionComponent>();
                if (pos->width > 0.0f)
                {
                    shown.push_back({pos->y, pos->width});
                    const auto c = ent->get<Simple2DObject>()->getColors();
                    EXPECT_EQ(c.x, 10.0f);
                    EXPECT_EQ(c.y, 60.0f);
                }
            }
            ASSERT_EQ(shown.size(), 1u);
            EXPECT_FLOAT_EQ(shown[0].first, f.ecs.getEntity(e->lineTexts[1])->get<PositionComponent>()->y);
            EXPECT_GT(shown[0].second, 300.0f);

            // Taken away: no band left
            e->lineBackgrounds.clear();
            e->needsRefresh = true;
            f.run(4);
            for (auto id : e->lineBackgroundRects)
                EXPECT_EQ(f.ecs.getEntity(id)->get<PositionComponent>()->width, 0.0f);
        }

        TEST(TextEditorWidget, DeletingTheEditorRemovesItsParts)
        {
            EditorFixture f;
            auto editor = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "one\ntwo");
            f.run(6);
            auto comp = f.editorOf(editor.entity.id);
            std::vector<_unique_id> parts = comp->lineTexts;
            parts.push_back(comp->background);
            parts.push_back(comp->cursorRect);
            ASSERT_GT(parts.size(), 2u);
            f.ecs.removeEntity(editor.entity.id);
            f.run(3);
            for (_unique_id id : parts)
                EXPECT_EQ(f.ecs.getEntity(id), nullptr) << "part " << id;
        }

        TEST(TextEditorWidget, HiddenEditorIgnoresClicksAndDrawsNothing)
        {
            EditorFixture f;
            auto shown = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "hello world");
            auto hidden = makeTextEditor(&f.ecs, 0.0f, 0.0f, 400.0f, 300.0f, "hello world");
            hidden.get<PositionComponent>()->setVisible(false);
            f.run(6);
            f.ecs.sendEvent(OnMouseClick(Point2D{200.0f, 10.0f}, SDL_BUTTON_LEFT));
            f.run(2);
            EXPECT_GT(f.editorOf(shown.entity.id)->buffer.cursor().column, 0u);
            EXPECT_EQ(f.editorOf(hidden.entity.id)->buffer.cursor().column, 0u);
            EXPECT_EQ(f.lineText(hidden.entity.id, 0), "");
        }

        // ---------------------------------------------------------------- Single-line fields

        namespace
        {
            struct SubmitCatcher : public System<Listener<TextEditorSubmitted>, StoragePolicy>
            {
                void onEvent(const TextEditorSubmitted& event) override { submitted.push_back(event.id); }
                std::vector<_unique_id> submitted;
            };
        }

        TEST(TextEditorWidget, SingleLineEnterSubmits)
        {
            EditorFixture f;
            auto* catcher = f.ecs.createSystem<SubmitCatcher>();
            auto field = makeTextEditor(&f.ecs, 0.0f, 0.0f, 300.0f, 30.0f, "a title");
            f.editorOf(field.entity.id)->singleLine = true;
            f.run(4);
            f.ecs.sendEvent(OnFocus{field.entity.id});
            f.run(2);

            f.ecs.sendEvent(OnSDLScanCode{SDL_SCANCODE_RETURN, 0});
            f.run(2);
            EXPECT_EQ(f.editorOf(field.entity.id)->text(), "a title");
            ASSERT_EQ(catcher->submitted.size(), 1u);
            EXPECT_EQ(catcher->submitted[0], field.entity.id);
        }

        // A multi-line field that sends on Enter (a console input): Shift+Enter breaks the line
        TEST(TextEditorWidget, SubmitOnEnterSends)
        {
            EditorFixture f;
            auto* catcher = f.ecs.createSystem<SubmitCatcher>();
            auto field = makeTextEditor(&f.ecs, 0.0f, 0.0f, 300.0f, 100.0f, "ask");
            f.editorOf(field.entity.id)->submitOnEnter = true;
            f.run(4);
            f.ecs.sendEvent(OnFocus{field.entity.id});
            f.run(2);

            f.ecs.sendEvent(OnSDLScanCode{SDL_SCANCODE_RETURN, 0});
            f.run(2);
            EXPECT_EQ(f.editorOf(field.entity.id)->text(), "ask");
            ASSERT_EQ(catcher->submitted.size(), 1u);
            EXPECT_EQ(catcher->submitted[0], field.entity.id);
        }

        TEST(TextEditorWidget, SubmitOnEnterShiftEnterBreaksTheLine)
        {
            EditorFixture f;
            auto* catcher = f.ecs.createSystem<SubmitCatcher>();
            auto field = makeTextEditor(&f.ecs, 0.0f, 0.0f, 300.0f, 100.0f, "ask");
            f.editorOf(field.entity.id)->submitOnEnter = true;
            f.editorOf(field.entity.id)->buffer.setCursor({0, 3}, false);
            f.run(4);
            f.ecs.sendEvent(OnFocus{field.entity.id});
            f.run(2);

            f.ecs.sendEvent(OnSDLScanCode{SDL_SCANCODE_RETURN, KMOD_SHIFT});
            f.run(2);
            EXPECT_EQ(f.editorOf(field.entity.id)->text(), "ask\n");
            EXPECT_TRUE(catcher->submitted.empty());
        }

        TEST(TextEditorWidget, SingleLinePasteJoinsLines)
        {
            EditorFixture f;
            auto field = makeTextEditor(&f.ecs, 0.0f, 0.0f, 300.0f, 30.0f, "");
            f.editorOf(field.entity.id)->singleLine = true;
            f.run(4);
            f.ecs.sendEvent(ClipboardText{field.entity.id, "a\nb\r\nc"});
            f.run(2);
            EXPECT_EQ(f.editorOf(field.entity.id)->text(), "a b c");
        }

        // The window takes the focus on a release over it (window.cpp): a click in the editor
        // still leaves the editor focused once the button is up, so it shows its cursor and types
        TEST(TextEditorWidget, AClickLeavesTheEditorFocusedAfterTheRelease)
        {
            EditorFixture f;
            f.ecs.createSystem<MouseClickSystem>(&f.input);

            auto window = f.ecs.createEntity();
            auto windowPos = f.ecs.attach<PositionComponent>(window);
            windowPos->setWidth(800.0f);
            windowPos->setHeight(600.0f);
            windowPos->setZ(-1);
            f.ecs.attach<UiAnchor>(window);
            f.ecs.attach<FocusableComponent>(window);
            f.ecs.attach<MouseLeftClickComponent>(window, makeCallable<OnFocus>(window.id));

            auto editor = makeTextEditor(&f.ecs, 100.0f, 100.0f, 400.0f, 300.0f, "hello");
            f.run(4);

            f.input.registerMouseMove(Point2D{200.0f, 150.0f}, Point2D{0.0f, 0.0f});
            f.input.registerMouseInput(SDL_BUTTON_LEFT, Input::InputState::MOUSEPRESS);
            f.run(3);
            f.input.registerMouseInput(SDL_BUTTON_LEFT, Input::InputState::MOUSERELEASE);
            f.run(3);

            EXPECT_TRUE(f.ecs.getEntity(editor.entity.id)->get<FocusableComponent>()->focused);
            EXPECT_FALSE(f.ecs.getEntity(window.id)->get<FocusableComponent>()->focused);

            f.ecs.sendEvent(OnSDLTextInput{"x"});
            f.run(2);
            EXPECT_EQ(f.editorOf(editor.entity.id)->text().size(), 6u);
        }
    }
}
