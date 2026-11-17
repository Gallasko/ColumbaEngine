// The article's right column: the outline of its chapters and the console where the author talks
// with Claude about the plan, the open file or a selection, and accepts or rejects its proposals
#include "writerview.h"
#include "common.h"

#include "2D/position.h"
#include "UI/focusable.h"

#include <algorithm>

#ifdef _WIN32
#include <SDL.h>
#else
#include <SDL2/SDL.h>
#endif

using namespace pg;

namespace writer
{
    using namespace view;

    namespace
    {
        std::string trimmed(const std::string& text)
        {
            const size_t first = text.find_first_not_of(" \t\r\n");
            if (first == std::string::npos)
                return "";
            return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
        }

        void setShown(EntitySystem* ecs, _unique_id id, bool shown)
        {
            if (auto ent = ecs->getEntity(id))
            {
                auto pos = ent->get<PositionComponent>();
                if (pos->isVisible() != shown)
                    pos->setVisible(shown);
            }
        }

        // The box's text replaced when it changed, shown from its end (the conversation) or its top
        void setBoxText(EntitySystem* ecs, _unique_id id, const std::string& text, std::string& shown, bool fromEnd)
        {
            if (text == shown)
                return;
            shown = text;
            if (auto ent = ecs->getEntity(id))
            {
                auto box = ent->get<TextEditorComponent>();
                box->setText(text);
                if (fromEnd)
                {
                    box->buffer.docEnd(false);
                    box->followCursor = true;
                }
            }
        }
    }

    void WriterSystem::loadConversation()
    {
        conversation = Conversation();
        if (slug.empty())
            return;
        auto result = runner->query({"conversation", slug, "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        auto parsed = json ? parseConversation(*json) : std::nullopt;
        if (parsed)
            conversation = *parsed;
        else
            addLog("conversation of " + slug + ": " + lastLineOf(result.out + result.err), LogKind::Failed);
        needsLayout = true;
    }

    std::string WriterSystem::consoleFile() const
    {
        if (not hasOpen or open.rel.empty())
            return "";
        if (open.kind == FileKind::Plan or open.kind == FileKind::Kept or open.kind == FileKind::Draft or open.kind == FileKind::Code)
            return open.rel;
        return "";
    }

    std::optional<Selection> WriterSystem::currentSelection()
    {
        auto e = editor();
        if (not e or mode != Mode::Article or consoleFile().empty() or not e->buffer.hasSelection())
            return std::nullopt;
        const auto [from, to] = e->buffer.selection();
        Selection s;
        s.file = consoleFile();
        s.fromLine = from.line;
        s.fromColumn = from.column;
        s.toLine = to.line;
        s.toColumn = to.column;
        s.text = e->buffer.selectedText();
        return s;
    }

    void WriterSystem::sendAsk()
    {
        if (not app.article or slug.empty())
            return;
        const std::string request = trimmed(fieldText(consoleInput));
        if (request.empty())
            return;
        const auto args = askArgs(slug, request, consoleFile(), currentSelection());
        requestRun(args, "");
        // Emptied once it runs; kept when it could not start (a command running)
        if (app.busy and app.runningArgs == args)
        {
            lastRequest = request;
            if (auto ent = ecsRef->getEntity(consoleInput))
                ent->get<TextEditorComponent>()->setText("");
        }
    }

    void WriterSystem::showConsoleFields(bool article)
    {
        setShown(ecsRef, conversationField, article);
        setShown(ecsRef, consoleInput, article);
        setShown(ecsRef, proposalField, article and conversation.pending.has_value());
    }

    void WriterSystem::recordEdit(bool outside)
    {
        if (app.busy or not hasOpen or not open.editable)
            return;
        const auto args = editedArgs(slug, open, outside);
        if (args.empty() or (args[1] != "-" and slug.empty()))
            return;
        auto result = runner->query(args);
        if (commandFailed(result.code, result.out))
            addLog("history: " + lastLineOf(result.out + result.err), LogKind::Failed);
    }

    void WriterSystem::layoutOutline(float x, float y0, float y1)
    {
        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float headH = lh + 12.0f;
        const float rowH = lh + slh + 12.0f;
        const size_t n = app.article ? app.article->chapters.size() : 0;
        // At most 30% of the column, less when the chapters need less
        const float bottom = std::min(y1, y0 + std::max(headH + rowH, (y1 - y0) * 0.3f));
        const float wanted = y0 + headH + static_cast<float>(n) * rowH + 8.0f;
        outlineTop = y0;
        outlineBottom = std::min(bottom, wanted);
        outlineContent = headH + static_cast<float>(n) * rowH + 8.0f;
        outlineScroll = std::clamp(outlineScroll, 0.0f, std::max(0.0f, outlineContent - (outlineBottom - y0)));

        painter.rect("outline.bg", x, y0, ConsoleW, outlineBottom - y0, Panel, 1.0f);
        painter.rect("outline.edge", x, y0, 1.0f, outlineBottom - y0, Grey, 2.0f);
        painter.rect("outline.line", x, outlineBottom - 1.0f, ConsoleW, 1.0f, Grey, 2.0f);
        if (not app.article)
            return;

        const float x0 = x + 12.0f, w = ConsoleW - 24.0f;
        float y = y0 + 6.0f - outlineScroll;
        auto visible = [&](float top, float h) { return top >= y0 and top + h <= outlineBottom; };
        if (visible(y, lh))
            painter.text("outline.heading", x0, y, "Outline", Ink, 3.0f, "ui-bold");
        y += headH;

        const bool idle = not app.busy;
        for (const auto& c : app.article->chapters)
        {
            const std::string key = "outline." + std::to_string(c.n);
            if (visible(y, rowH))
            {
                std::string opens = "plan.md";
                if (c.hasKept)
                    opens = "chapters/" + twoDigits(c.n) + ".md";
                else if (not c.drafts.empty())
                    opens = "chapters/" + twoDigits(c.n) + "-" + c.drafts[0] + ".md";
                if (hasOpen and open.chapter == c.n and (open.kind == FileKind::Kept or open.kind == FileKind::Draft))
                    painter.rect(key + ".sel", x + 1.0f, y - 2.0f, ConsoleW - 1.0f, rowH - 4.0f, Selected, 2.0f);
                hit(x, y - 2.0f, ConsoleW, rowH - 4.0f, [this, opens]() { openRel(opens); });

                // The title and, on its right, where the chapter stands (plan changed, in amber)
                std::string state = c.kept.empty() ? (c.drafts.empty() ? "no draft" : "drafted") : (c.kept == "mine" ? "yours" : "kept");
                if (c.markers > 0)
                    state += " · " + std::to_string(c.markers) + (c.markers == 1 ? " marker" : " markers");
                if (c.planChanged)
                    state = "plan changed";
                const float stateW = painter.width(state, "ui", Painter::SmallScale);
                const float slhGap = (lh - slh) * 0.5f;
                painter.text(key + ".state", x0 + w - stateW, y + slhGap, state, c.planChanged ? Amber : Faint, 3.0f, "ui", Painter::SmallScale);
                painter.text(key + ".title", x0, y, painter.fit(std::to_string(c.n) + ". " + c.title, w - stateW - 10.0f), Ink, 3.0f);

                // What it answers; Still fits after it when the plan changed
                const float ay = y + lh + 2.0f;
                float answersW = w - 12.0f;
                if (c.planChanged)
                {
                    const std::string fits = "Still fits";
                    const float fw = painter.width(fits, "ui", Painter::SmallScale);
                    link(key + ".fits", x0 + w - fw, ay, fits, idle, [this, n = c.n]() { requestRun({"fits", slug, std::to_string(n)}, ""); }, nullptr);
                    answersW -= fw + 10.0f;
                }
                painter.text(key + ".answers", x0 + 12.0f, ay, painter.fit(c.answers.empty() ? "-" : c.answers, answersW, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
            }
            y += rowH;
        }
    }

    void WriterSystem::layoutConsole(float x, float y0, float y1)
    {
        painter.rect("console.bg", x, y0, ConsoleW, y1 - y0, Background, 1.0f);
        painter.rect("console.edge", x, y0, 1.0f, y1 - y0, Grey, 2.0f);
        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float x0 = x + 12.0f, w = ConsoleW - 24.0f;
        const bool idle = not app.busy and app.article.has_value();

        float y = y0 + 8.0f;
        painter.text("console.heading", x0, y, "Claude", Ink, 3.0f, "ui-bold");
        const std::string fresh = "New conversation";
        link("console.new", x0 + w - painter.width(fresh, "ui", Painter::SmallScale), y + 2.0f, fresh, idle and not conversation.turns.empty(),
             [this]() { requestRun({"converse", slug, "--new"}, ""); }, nullptr);
        y += lh + 8.0f;

        // From the bottom: the request and Send, what it is about, the proposal, then the conversation
        const float inputH = 52.0f, sendW = 70.0f;
        const float iy = y1 - 8.0f - inputH;
        placeField(consoleInput, x0, iy, w - sendW - 8.0f, inputH);
        button("console.send", x0 + w - sendW, iy, sendW, 30.0f, "Send", idle, [this]() { sendAsk(); });

        const auto selection = currentSelection();
        std::string about;
        if (selection)
            about = selectionLabel(*selection);
        else
            about = consoleFile().empty() ? "About the article" : "About " + consoleFile() + " · Ctrl+L: ask about a selection";
        const float ly = iy - slh - 6.0f;
        painter.text("console.about", x0, ly, painter.fit(about, w, "ui", Painter::SmallScale), selection ? Blue : Faint, 3.0f, "ui", Painter::SmallScale);

        float convBottom = ly - 6.0f;
        setShown(ecsRef, proposalField, mode == Mode::Article and conversation.pending.has_value());
        if (conversation.pending)
        {
            const Proposal& p = *conversation.pending;
            const float bh = 28.0f;
            const float by = convBottom - bh;
            button("proposal.accept", x0 + w - 200.0f, by, 96.0f, bh, "Accept", idle, [this, id = p.id]() { requestRun({"apply", slug, id}, ""); });
            button("proposal.reject", x0 + w - 96.0f, by, 96.0f, bh, "Reject", idle, [this, id = p.id]() { requestRun({"reject", slug, id}, ""); });
            const std::string shown = (p.why.empty() ? "" : p.why + "\n\n") + proposalText(p);
            // As tall as its lines need (long lines wrap: a little more), at most 65% of the room:
            // the proposal is what the author reads now, the conversation scrolls
            const float lines = static_cast<float>(std::count(shown.begin(), shown.end(), '\n') + 2);
            const float ph = std::clamp(lines * (lh + 8.0f), 60.0f, std::max(60.0f, (by - y) * 0.65f));
            const float py = by - 6.0f - ph;
            placeField(proposalField, x0, py, w, ph);
            painter.text("proposal.heading", x0, py - slh - 4.0f, "Proposal", Amber, 3.0f, "ui", Painter::SmallScale);
            setBoxText(ecsRef, proposalField, shown, shownProposal, false);
            convBottom = py - slh - 10.0f;
        }

        // The last turn in white, the ones before greyed, Claude thinking in blue
        const bool thinking = app.busy and app.runningArgs.size() >= 3 and app.runningArgs[0] == "ask" and app.runningArgs[1] == slug;
        std::string text;
        std::vector<std::optional<texteditor::Rgba>> colours;
        for (const auto& line : conversationLines(conversation, thinking ? app.runningArgs[2] : ""))
        {
            texteditor::Rgba colour{140, 147, 158, 255};
            if (line.kind == ConsoleLineKind::Last)
                colour = {240, 240, 245, 255};
            else if (line.kind == ConsoleLineKind::Thinking)
                colour = {110, 168, 255, 255};
            // A reply of several lines: each of them in its colour
            size_t start = 0;
            while (true)
            {
                const size_t end = line.text.find('\n', start);
                text += (colours.empty() ? "" : "\n") + line.text.substr(start, end == std::string::npos ? std::string::npos : end - start);
                colours.push_back(colour);
                if (end == std::string::npos)
                    break;
                start = end + 1;
            }
        }
        if (text != shownConversation)
            if (auto ent = ecsRef->getEntity(conversationField))
            {
                auto box = ent->get<TextEditorComponent>();
                box->lineColours = colours;
                box->needsRefresh = true;
            }
        setBoxText(ecsRef, conversationField, text, shownConversation, true);
        placeField(conversationField, x0, y, w, std::max(40.0f, convBottom - y));
    }

    void WriterSystem::onEvent(const OnSDLScanCode& event)
    {
        if (mode != Mode::Article)
            return;
        const bool ctrl = event.mod & KMOD_CTRL;
        if (ctrl and event.key == SDL_SCANCODE_L and typingField != consoleInput)
            ecsRef->sendEvent(OnFocus{consoleInput});
        else if (event.key == SDL_SCANCODE_ESCAPE and typingField == consoleInput)
            ecsRef->sendEvent(OnFocus{editorId});
    }
}
