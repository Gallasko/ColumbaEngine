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

    namespace
    {
        // The git diff's colours: removed in red, added in green, each on a band of its colour
        const texteditor::Rgba RemovedInk{240, 128, 128, 255}, RemovedBand{74, 32, 36, 255};
        const texteditor::Rgba AddedInk{132, 214, 142, 255}, AddedBand{30, 64, 40, 255};

        // Colours of lines given as "- …" and "+ …" (the proposal box) or by kind (the editor's diff)
        void colourDiff(TextEditorComponent* box, const std::vector<DiffKind>& kinds)
        {
            box->lineColours.assign(kinds.size(), std::nullopt);
            box->lineBackgrounds.assign(kinds.size(), std::nullopt);
            for (size_t i = 0; i < kinds.size(); ++i)
            {
                if (kinds[i] == DiffKind::Removed)
                {
                    box->lineColours[i] = RemovedInk;
                    box->lineBackgrounds[i] = RemovedBand;
                }
                else if (kinds[i] == DiffKind::Added)
                {
                    box->lineColours[i] = AddedInk;
                    box->lineBackgrounds[i] = AddedBand;
                }
            }
            box->needsRefresh = true;
        }

        // A new text in the editor seen where the old one was (setText scrolls to the top), with
        // the line `at` brought into view
        void setTextAt(TextEditorComponent* e, const std::string& text, size_t at)
        {
            const size_t top = e->topVisual;
            e->setText(text);
            e->topVisual = top;
            e->buffer.setCursor({std::min(at, e->buffer.lines().size() - 1), 0}, false);
            e->followCursor = true;
        }
    }

    void WriterSystem::loadProposalView()
    {
        proposalView.reset();
        if (slug.empty() or not conversation.pending)
            return;
        auto result = runner->query({"proposal", slug, "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        if (json)
            proposalView = parseProposalView(*json);
        else
            addLog("proposal of " + slug + ": " + lastLineOf(result.out + result.err), LogKind::Failed);
    }

    void WriterSystem::refreshEditorView()
    {
        auto e = editor();
        if (not e)
            return;
        auto fileOfOpen = [this]() -> const ProposalFile* {
            if (mode != Mode::Article or not diffShown or not proposalView or not proposalView->problem.empty() or not hasOpen)
                return nullptr;
            for (const auto& f : proposalView->files)
                if (f.file == open.rel)
                    return &f;
            return nullptr;
        };
        const ProposalFile* shown = fileOfOpen();
        // The author's unsaved text is saved first, and the diff made from it
        if (shown and not showingDiff and e->dirty())
        {
            if (not save())
                return;
            loadProposalView();
            shown = fileOfOpen();
        }
        if (shown)
        {
            const auto lines = diffLines(shown->current, shown->applied);
            std::string text;
            std::vector<DiffKind> kinds;
            for (const auto& line : lines)
            {
                text += (kinds.empty() ? "" : "\n") + line.text;
                kinds.push_back(line.kind);
            }
            if (not showingDiff or e->text() != text)
            {
                // The diff opens on the common head: its first change is on the same line in the
                // diff, the file and the file applied
                diffAt = 0;
                while (diffAt < kinds.size() and kinds[diffAt] == DiffKind::Same)
                    ++diffAt;
                setTextAt(e, text, diffAt);
                e->readOnly = true;
                colourDiff(e, kinds);
                showingDiff = true;
                needsLayout = true;
            }
            return;
        }
        if (showingDiff)
        {
            // Back to the file, as it is on disk now (Accept may have changed it)
            showingDiff = false;
            e->lineColours.clear();
            e->lineBackgrounds.clear();
            if (auto onDisk = readFile(open.path))
                known = *onDisk;
            setTextAt(e, known, diffAt);
            e->readOnly = not open.editable;
            e->needsRefresh = true;
            markers = countMarkers(known);
            needsLayout = true;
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
        loadProposalView();
        refreshEditorView();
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
        // The cursor on a marker that has a figure: Claude sees it (its source, a picture) to fix it
        const auto here = figureHere();
        const std::string figure = here and here->figure ? here->figure->id : "";
        const auto args = askArgs(slug, request, consoleFile(), currentSelection(), figure);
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
        const auto figureHereNow = figureHere();
        std::string about;
        if (figureHereNow and figureHereNow->figure and not selection)
            about = "About figure " + figureHereNow->figure->id + " · Claude sees it and can fix it";
        else if (selection)
            about = selectionLabel(*selection);
        else
            about = consoleFile().empty() ? "About the article" : "About " + consoleFile() + " · Ctrl+L: ask about a selection";
        const float ly = iy - slh - 6.0f;
        painter.text("console.about", x0, ly, painter.fit(about, w, "ui", Painter::SmallScale), selection ? Blue : Faint, 3.0f, "ui", Painter::SmallScale);

        float convBottom = ly - 6.0f;
        setShown(ecsRef, proposalField, mode == Mode::Article and conversation.pending.has_value());
        const auto here = conversation.pending ? std::nullopt : figureHere();
        setShown(ecsRef, figurePathField, mode == Mode::Article and here.has_value());
        if (here)
            convBottom = layoutFigureCard(*here, x0, w, convBottom) - 8.0f;
        else if (conversation.pending)
        {
            const Proposal& p = *conversation.pending;
            const float bh = 28.0f;
            const float by = convBottom - bh;
            button("proposal.accept", x0 + w - 200.0f, by, 96.0f, bh, "Accept", idle, [this, id = p.id]() { requestRun({"apply", slug, id}, ""); });
            button("proposal.reject", x0 + w - 96.0f, by, 96.0f, bh, "Reject", idle, [this, id = p.id]() { requestRun({"reject", slug, id}, ""); });
            std::string shown = (p.why.empty() ? "" : p.why + "\n\n") + proposalText(p);
            if (proposalView and not proposalView->problem.empty())
                shown += "\n\nCannot be applied now: " + proposalView->problem;
            // As tall as its lines need (long lines wrap: a little more), at most 65% of the room:
            // the proposal is what the author reads now, the conversation scrolls
            const float lines = static_cast<float>(std::count(shown.begin(), shown.end(), '\n') + 2);
            const float ph = std::clamp(lines * (lh + 8.0f), 60.0f, std::max(60.0f, (by - y) * 0.65f));
            const float py = by - 6.0f - ph;
            placeField(proposalField, x0, py, w, ph);
            painter.text("proposal.heading", x0, py - slh - 4.0f, "Proposal", Amber, 3.0f, "ui", Painter::SmallScale);
            // Shown in the editor as a diff (for the files it changes), or not
            const std::string toggle = diffShown ? "Hide in the editor" : "Show in the editor";
            link("proposal.toggle", x0 + w - painter.width(toggle, "ui", Painter::SmallScale), py - slh - 4.0f, toggle, true, [this]() {
                diffShown = not diffShown;
                refreshEditorView();
            }, nullptr);
            if (shown != shownProposal)
                if (auto ent = ecsRef->getEntity(proposalField))
                {
                    std::vector<DiffKind> kinds;
                    size_t start = 0;
                    while (start <= shown.size())
                    {
                        const size_t end = std::min(shown.find('\n', start), shown.size());
                        const std::string line = shown.substr(start, end - start);
                        kinds.push_back(line.rfind("- ", 0) == 0 ? DiffKind::Removed : line.rfind("+ ", 0) == 0 ? DiffKind::Added : DiffKind::Same);
                        start = end + 1;
                    }
                    colourDiff(ent->get<TextEditorComponent>(), kinds);
                }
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

    std::optional<WriterSystem::FigureHere> WriterSystem::figureHere()
    {
        auto e = editor();
        if (not e or mode != Mode::Article or not hasOpen or open.kind != FileKind::Kept or not app.article or showingDiff)
            return std::nullopt;
        const auto marker = markerAt(e->buffer.lines(), e->buffer.cursor().line);
        if (not marker)
            return std::nullopt;
        for (const auto& c : app.article->chapters)
            if (c.n == open.chapter)
                return FigureHere{c.n, *marker, figureFor(c, *marker)};
        return std::nullopt;
    }

    float WriterSystem::layoutFigureCard(const FigureHere& here, float x0, float w, float bottom)
    {
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float bh = 26.0f;
        const bool idle = not app.busy;
        const Figure* f = here.figure;
        const bool hasCandidates = f and not f->candidates.empty();
        // The note for Again and Claude's SVG: what the request box holds
        auto withNote = [this](std::vector<std::string> args) {
            const std::string note = fieldText(consoleInput);
            if (note.find_first_not_of(" \t\r\n") != std::string::npos)
                args.push_back(note);
            return args;
        };
        // By value: the buttons' actions run on a later click, after this layout and its locals
        // are gone (and a state reload replaces the figures)
        auto target = [chapter = here.chapter, marker = here.marker, id = f ? f->id : std::string()]() {
            if (not id.empty())
                return std::vector<std::string>{id};
            return std::vector<std::string>{std::to_string(chapter), "--marker", marker};
        };
        auto runAndClear = [this](const std::vector<std::string>& args, bool usedNote) {
            requestRun(args, "");
            if (usedNote and app.busy and app.runningArgs == args)
                if (auto ent = ecsRef->getEntity(consoleInput))
                    ent->get<TextEditorComponent>()->setText("");
        };

        // From the bottom: the file's path and Use a file; Make or Again and Claude's SVG; Pick
        float y = bottom - bh;
        placeField(figurePathField, x0, y, w - 100.0f, bh);
        button("figure.file", x0 + w - 92.0f, y, 92.0f, bh, "Use a file", idle, [this, target]() {
            const std::string path = fieldText(figurePathField);
            if (path.empty())
            {
                addLog("Use a file: type the file's path first", LogKind::Failed);
                return;
            }
            std::vector<std::string> args{"visual-file", slug};
            for (const auto& a : target())
                args.push_back(a);
            args.push_back(path);
            requestRun(args, "");
        }, 3.0f);
        y -= bh + 6.0f;
        if (not hasCandidates)
            button("figure.make", x0, y, 76.0f, bh, "Make", idle, [this, here, runAndClear]() {
                runAndClear({"visual", slug, std::to_string(here.chapter), "--marker", here.marker}, false);
            }, 3.0f);
        else
            button("figure.again", x0, y, 76.0f, bh, "Again", idle, [this, here, withNote, runAndClear]() {
                auto args = withNote({"visual", slug, std::to_string(here.chapter), "--marker", here.marker, "--again"});
                runAndClear(args, args.size() > 7);
            }, 3.0f);
        button("figure.claude", x0 + 84.0f, y, 140.0f, bh, "Claude's SVG", idle, [this, target, withNote, runAndClear]() {
            std::vector<std::string> args{"visual-claude", slug};
            for (const auto& a : target())
                args.push_back(a);
            const size_t before = args.size();
            args = withNote(args);
            runAndClear(args, args.size() > before);
        }, 3.0f);
        // The figure off this marker, kept to attach again (here or elsewhere)
        if (f)
            button("figure.detach", x0 + w - 80.0f, y, 80.0f, bh, "Detach", idle, [this, id = f->id]() {
                requestRun(detachArgs(slug, id), "");
            }, 3.0f);
        if (hasCandidates)
        {
            y -= bh + 6.0f;
            painter.text("figure.pick", x0, y + (bh - slh) * 0.5f, "Pick", Dim, 3.0f, "ui", Painter::SmallScale);
            float px = x0 + painter.width("Pick", "ui", Painter::SmallScale) + 8.0f;
            for (const auto& c : f->candidates)
            {
                const std::string label = std::to_string(c.n);
                button("figure.pick." + label, px, y, 30.0f, bh, label, idle and c.n != f->chosen, [this, id = f->id, label]() {
                    requestRun({"visual-pick", slug, id, label}, "");
                }, 3.0f);
                px += 36.0f;
            }
        }
        // The candidates, one a line (as the preview numbers them), then the heading
        if (f)
            for (auto it = f->candidates.rbegin(); it != f->candidates.rend(); ++it)
            {
                y -= slh + 3.0f;
                std::string line = std::to_string(it->n) + " · " + it->kind + " · " + it->source;
                if (it->n == f->chosen)
                    line += " · chosen";
                for (const auto& flag : it->flags)
                    line += " · " + flag;
                painter.text("figure.c." + std::to_string(it->n), x0, y, painter.fit(line, w, "ui", Painter::SmallScale), it->n == f->chosen ? Green : (it->flags.empty() ? Dim : Amber), 3.0f, "ui", Painter::SmallScale);
            }
        else
        {
            // The figures no marker holds, to attach here: the most alike first
            const auto offered = app.article ? detachedByLikeness(app.article->detached, here.marker, 3) : std::vector<const Figure*>{};
            for (auto it = offered.rbegin(); it != offered.rend(); ++it)
            {
                const Figure* d = *it;
                y -= bh + 4.0f;
                std::string line = d->id + " · " + (d->chosen ? std::to_string(d->chosen) + " chosen" : std::string("none chosen")) + " · " + d->marker;
                painter.text("figure.left." + d->id, x0, y + (bh - slh) * 0.5f, painter.fit(line, w - 84.0f, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
                button("figure.attach." + d->id, x0 + w - 76.0f, y, 76.0f, bh, "Attach", idle, [this, id = d->id, chapter = here.chapter, marker = here.marker]() {
                    requestRun(attachArgs(slug, id, chapter, marker), "");
                }, 3.0f);
            }
            if (not offered.empty())
            {
                y -= slh + 3.0f;
                painter.text("figure.left", x0, y, "Left-behind figures, the most alike first:", Dim, 3.0f, "ui", Painter::SmallScale);
            }
            y -= slh + 3.0f;
            painter.text("figure.none", x0, y, "No figure for this marker yet: Make one, or Claude's SVG, or a file.", Dim, 3.0f, "ui", Painter::SmallScale);
        }
        y -= slh + 6.0f;
        painter.text("figure.heading", x0, y, painter.fit("Figure · " + here.marker, w, "ui", Painter::SmallScale), Amber, 3.0f, "ui", Painter::SmallScale);
        return y;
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
