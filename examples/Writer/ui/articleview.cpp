// The article screen: its files, the editor and the disk check, the pipeline strip, the preview
#include "writerview.h"
#include "common.h"

#include "2D/position.h"
#include "UI/focusable.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#ifdef _WIN32
#include <SDL.h>
#else
#include <SDL2/SDL.h>
#endif

using namespace pg;

namespace writer
{
    using namespace view;

    // ------------------------------------------------------------------------------- articles and files

    void WriterSystem::loadArticles()
    {
        auto result = runner->query({"articles", "--json"});
        auto json = commandFailed(result.code, result.out) ? std::nullopt : lastJsonLine(result.out);
        auto parsed = json ? parseArticles(*json) : std::nullopt;
        if (not parsed)
        {
            addLog("articles: " + lastLineOf(result.out + result.err), LogKind::Failed);
            return;
        }
        articles = *parsed;
        needsLayout = true;
    }

    void WriterSystem::openArticle(const std::string& wanted)
    {
        if (not showScreen(Mode::Article, tab))
            return;
        slug = wanted;
        closeInstructions();
        // A command still running (it may be another article's) stays shown and keeps the buttons off
        const bool busy = app.busy;
        const std::vector<std::string> running = app.runningArgs;
        app = AppState();
        app.busy = busy;
        app.runningArgs = running;
        hasOpen = false;
        open = FileEntry();
        if (auto e = editor())
        {
            e->setText("");
            e->readOnly = true;
        }
        refreshState();
        loadConversation();
        if (not app.article)
        {
            // Its plan cannot be read: open it, to fix it
            openRel("plan.md");
            return;
        }

        // Open what the next step is about, else the plan
        Screen screen = buildScreen(app);
        std::string rel = "plan.md";
        const int n = app.article->next.n;
        for (const auto& chip : screen.chips)
            if (n > 0 and chip.label.rfind(std::to_string(n) + ". ", 0) == 0 and not chip.opens.empty())
                rel = chip.opens;
        openRel(rel);
    }

    void WriterSystem::refreshState()
    {
        if (slug.empty())
            return;
        auto result = runner->query({"state", slug});
        applyQuery(app, result.code, result.out + result.err);
        if (not app.stateError.empty() and app.stateError != lastStateError)
            addLog("state of " + slug + ": " + app.stateError, LogKind::Failed);
        lastStateError = app.stateError;
        if (app.article)
            files = articleFiles(paths.writer, *app.article);
        needsLayout = true;
    }

    void WriterSystem::openRel(const std::string& rel)
    {
        if (rel.empty())
            return;
        if (rel == "posts")
        {
            openPosts();
            return;
        }
        for (const auto& f : files)
            if (f.rel == rel)
            {
                openEntry(f);
                return;
            }

        // The published article (absolute, or under the site), or a file not listed
        FileEntry entry;
        if (app.article and app.article->published and rel == app.article->publishedPath)
        {
            entry.kind = FileKind::Published;
            entry.path = rel[0] == '/' ? rel : paths.site + "/" + rel;
            entry.label = "published";
        }
        else
        {
            entry.kind = FileKind::Plan;
            entry.path = articleDir() + "/" + rel;
            entry.rel = rel;
            entry.label = rel;
        }
        entry.editable = isEditable(entry.kind) and readFile(entry.path).has_value();
        openEntry(entry);
    }

    void WriterSystem::openEntry(FileEntry entry, const std::optional<std::string>& given)
    {
        auto e = editor();
        if (not e)
            return;
        if (hasOpen and open.path == entry.path and open.kind == entry.kind and not given)
            return;
        // Unsaved edits that cannot be saved (changed on disk: the bar asks) keep the file open
        if (not save())
            return;

        std::string text;
        if (given)
            text = *given;
        else if (auto read = readFile(entry.path))
            text = *read;
        else
            addLog("cannot read " + entry.path, LogKind::Failed);

        e->setText(text);
        e->readOnly = not entry.editable;
        e->lineColours.clear();
        e->lineBackgrounds.clear();
        e->needsRefresh = true;
        showingDiff = false;
        open = entry;
        hasOpen = true;
        known = text;
        savedDuringCommand = false;
        markers = countMarkers(text);
        app.openPath = entry.rel;
        autosave.saved();
        diskBar = false;
        needsLayout = true;
        // Changes made to it elsewhere since the history last saw it
        recordEdit(true);
        // A proposal pending on it: shown as a diff
        refreshEditorView();
    }

    // The posts the tool prepared, from record.json, as a page to read
    void WriterSystem::openPosts()
    {
        std::string page = "# Posts\n\n";
        auto record = readFile(articleDir() + "/record.json");
        Json json = record ? Json::parse(*record, nullptr, false) : Json();
        if (json.is_object() and json.contains("posts") and json["posts"].is_array())
        {
            for (const auto& post : json["posts"])
            {
                if (not post.is_object())
                    continue;
                page += "## " + post.value("platform", std::string("?")) + " — " + post.value("where", std::string()) + "\n\n";
                const std::string title = post.value("title", std::string());
                if (not title.empty())
                    page += "**" + title + "**\n\n";
                page += post.value("text", std::string()) + "\n\n";
            }
        }
        else
            page += "No post yet.\n";

        FileEntry entry;
        entry.kind = FileKind::Posts;
        entry.path = articleDir() + "/record.json#posts";
        entry.rel = "posts";
        entry.label = "posts";
        entry.editable = false;
        openEntry(entry, page);
    }

    bool WriterSystem::save()
    {
        auto e = editor();
        if (not e or not hasOpen or not open.editable or not e->dirty())
            return true;

        // Changed on disk since it was read: never written over unasked, the bar asks
        auto onDisk = readFile(open.path);
        if (onDisk and *onDisk != known)
        {
            diskBar = true;
            needsLayout = true;
            return false;
        }

        const std::string text = e->text();
        if (not writeFile(open.path, text))
        {
            addLog("could not save " + open.path, LogKind::Failed);
            return false;
        }
        known = text;
        e->markSaved();
        autosave.saved();
        // A figure's description: drawn again once saved
        if (open.kind == FileKind::Figure and open.rel.size() > 8)
            drawAfterSave = open.rel.substr(8, open.rel.find('/', 8) - 8);
        // Saved: the preview reads the file again
        liveMirror.saved();
        if (not liveRel(open).empty())
            removeLive(articleDir(), liveRel(open));
        if (app.busy)
            savedDuringCommand = true;
        recordEdit(false);
        // A saved chapter can change the next step (write → mine, a stitch due again)
        if (open.kind == FileKind::Kept or open.kind == FileKind::Plan)
            refreshState();
        needsLayout = true;
        return true;
    }

    void WriterSystem::checkDisk()
    {
        auto e = editor();
        if (not e or not hasOpen or open.kind == FileKind::Posts or diskBar)
            return;
        auto onDisk = readFile(open.path);
        // The editor shows the proposal's diff: a change on disk makes the diff again
        if (showingDiff)
        {
            if (onDisk and *onDisk != known)
            {
                known = *onDisk;
                loadProposalView();
                refreshEditorView();
            }
            return;
        }
        switch (diskVerdict(known, onDisk, e->dirty(), savedDuringCommand))
        {
            case DiskVerdict::Same:
                break;
            case DiskVerdict::Reload:
                e->setText(*onDisk);
                known = *onDisk;
                markers = countMarkers(known);
                needsLayout = true;
                break;
            case DiskVerdict::Ask:
                diskBar = true;
                needsLayout = true;
                break;
        }
    }

    void WriterSystem::layoutStrip(float y, float h)
    {
        painter.rect("strip.bg", 0.0f, y, width, h, Panel, 1.0f);
        const float bh = 32.0f;
        const float by = y + 8.0f;

        if (instructions)
        {
            // The question above, the field and the buttons under it
            painter.rect("note.bg", 0.0f, y, width, h, AmberDark, 4.0f);
            const float slh = painter.lineHeight("ui", Painter::SmallScale);
            painter.text("note.question", 16.0f, y + 4.0f, painter.fit(instructions->question, width - 32.0f, "ui", Painter::SmallScale), Ink, 5.0f, "ui", Painter::SmallScale);
            const float fy = y + 4.0f + slh + 4.0f;
            const float fh = std::max(24.0f, y + h - 6.0f - fy);
            const float buttonsW = 100.0f + 8.0f + 100.0f;
            placeField(noteField, 16.0f, fy, width - 32.0f - buttonsW - 12.0f, fh);
            button("note.draft", width - 16.0f - buttonsW, fy, 100.0f, fh, "Draft", true, [this]() { startDraft(); }, 5.0f);
            button("note.cancel", width - 16.0f - 100.0f, fy, 100.0f, fh, "Cancel", true, [this]() { closeInstructions(); }, 5.0f);
            return;
        }

        if (confirm)
        {
            painter.rect("confirm.bg", 0.0f, y, width, h, AmberDark, 4.0f);
            const float lh = painter.lineHeight();
            painter.text("confirm.question", 16.0f, by + (bh - lh) * 0.5f, painter.fit(confirm->question, width - 300.0f), Ink, 5.0f);
            button("confirm.yes", width - 16.0f - 220.0f, by, 100.0f, bh, "Yes", true, [this]() {
                auto args = confirm->args;
                confirm.reset();
                run(args);
            }, 5.0f);
            button("confirm.no", width - 16.0f - 110.0f, by, 110.0f, bh, "Cancel", true, [this]() { confirm.reset(); }, 5.0f);
            return;
        }

        if (not app.article)
            return;
        Screen screen = buildScreen(app);

        const float mainW = 280.0f;
        const float mainX = width - 16.0f - mainW;
        button("strip.main", mainX, by, mainW, bh, screen.main.label, screen.main.enabled, [this, args = screen.main.args, ask = screen.main.confirm]() { requestRun(args, ask); });
        if (not screen.main.enabled and not screen.main.reason.empty())
        {
            const std::string reason = painter.fit(screen.main.reason, mainW, "ui", Painter::SmallScale);
            painter.text("strip.reason", mainX + (mainW - painter.width(reason, "ui", Painter::SmallScale)) * 0.5f, by + bh + 3.0f, reason, Dim, 3.0f, "ui", Painter::SmallScale);
        }

        float chipsEnd = mainX - 12.0f;
        if (screen.keepDraft.enabled)
        {
            const float keepW = 150.0f;
            button("strip.keep", mainX - 12.0f - keepW, by, keepW, bh, screen.keepDraft.label, true,
                   [this, args = screen.keepDraft.args, ask = screen.keepDraft.confirm]() { requestRun(args, ask); });
            chipsEnd = mainX - 24.0f - keepW;
        }

        const float gap = 6.0f;
        const size_t n = screen.chips.size();
        const float chipW = n > 0 ? std::max(24.0f, (chipsEnd - 16.0f - gap * static_cast<float>(n - 1)) / static_cast<float>(n)) : 0.0f;
        const float lh = painter.lineHeight("ui", Painter::SmallScale);
        for (size_t i = 0; i < n; ++i)
        {
            const Chip& chip = screen.chips[i];
            const std::string key = "chip." + std::to_string(i);
            const float x = 16.0f + static_cast<float>(i) * (chipW + gap);
            Colour fill = Grey, ink = Ink;
            switch (chip.kind)
            {
                case ChipKind::Done: fill = Green; break;
                case ChipKind::Running: fill = Blue; break;
                case ChipKind::Todo: fill = Grey; ink = Dim; break;
                case ChipKind::Author: fill = AmberDark; ink = Amber; break;
            }
            if (chip.kind == ChipKind::Author)
            {
                painter.rect(key + ".edge", x, by, chipW, bh, Amber, 2.0f);
                painter.rect(key + ".bg", x + 2.0f, by + 2.0f, chipW - 4.0f, bh - 4.0f, fill, 3.0f);
            }
            else
                painter.rect(key + ".bg", x, by, chipW, bh, fill, 2.0f);
            painter.text(key + ".label", x + 6.0f, by + (bh - lh) * 0.5f, painter.fit(chip.label, chipW - 12.0f, "ui", Painter::SmallScale), ink, 4.0f, "ui", Painter::SmallScale);
            if (not chip.opens.empty())
                hit(x, by, chipW, bh, [this, rel = chip.opens]() { openRel(rel); });
        }
    }

    void WriterSystem::layoutFiles(float y0, float y1)
    {
        painter.rect("files.bg", 0.0f, y0, FilesW, y1 - y0, Panel, 1.0f);
        if (not app.article)
            return;

        const float lh = painter.lineHeight();
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float rowH = lh + 8.0f;
        float y = y0 + 8.0f - filesScroll;
        int row = 0;
        const bool idle = not app.busy;

        // A row shows only inside the panel: rows scrolled out are left unplaced (emptied)
        auto visible = [&](float top, float h) { return top >= y0 and top + h <= y1; };

        auto fileRow = [&](const FileEntry& f, float indent) {
            const std::string key = "files.row." + std::to_string(row++);
            if (visible(y, rowH))
            {
                const bool isOpen = hasOpen and open.path == f.path;
                if (isOpen)
                    painter.rect(key + ".sel", 0.0f, y, FilesW, rowH, Selected, 2.0f);
                std::string label = f.label;
                if (f.kind == FileKind::Kept)
                    for (const auto& c : app.article->chapters)
                        if (c.n == f.chapter and not c.kept.empty())
                            label += c.kept == "mine" ? "  · yours" : "  · kept from " + c.kept;
                painter.text(key, 16.0f + indent, y + 4.0f, painter.fit(label, FilesW - 24.0f - indent), f.editable ? Ink : Dim, 3.0f);
                hit(0.0f, y, FilesW, rowH, [this, f]() { openEntry(f); });
            }
            y += rowH;
        };

        for (const auto& f : files)
            if (f.kind == FileKind::Plan)
                fileRow(f, 0.0f);

        for (const auto& c : app.article->chapters)
        {
            const std::string key = "files.ch." + std::to_string(c.n);
            y += 6.0f;
            if (visible(y, rowH))
                painter.text(key + ".title", 16.0f, y + 4.0f, painter.fit(std::to_string(c.n) + ". " + c.title, FilesW - 24.0f, "ui-bold"), Dim, 3.0f, "ui-bold");
            y += rowH;

            // The chapter's links, wrapped to a second line when they do not fit the panel
            struct Link { std::string name, label; bool enabled; std::function<void()> action; };
            std::vector<Link> links;
            if (not c.hasKept)
                links.push_back({"mine", "Write my own", true, [this, n = c.n]() {
                    writeMyOwn(paths.writer, slug, n);
                    refreshState();
                    openRel("chapters/" + twoDigits(n) + ".md");
                }});
            if (not c.drafts.empty())
                links.push_back({"redraft", "Redraft", idle, [this, n = c.n]() { requestRun({"draft", slug, std::to_string(n), "--again"}, ""); }});
            links.push_back({"code", c.hasCode ? "Code again" : "Find code", idle, [this, n = c.n]() { requestRun({"code", slug, std::to_string(n)}, ""); }});

            float x = 28.0f;
            for (auto& l : links)
            {
                const float w = painter.width(l.label, "ui", Painter::SmallScale);
                if (x > 28.0f and x + w > FilesW - 8.0f)
                {
                    x = 28.0f;
                    y += slh + 4.0f;
                }
                float advance = 0.0f;
                if (visible(y, slh + 6.0f))
                    link(key + "." + l.name, x, y, l.label, l.enabled, l.action, &advance);
                else
                    advance = w + 12.0f;
                x += advance;
            }
            y += slh + 8.0f;

            for (const auto& f : files)
                if (f.chapter == c.n and (f.kind == FileKind::Kept or f.kind == FileKind::Draft or f.kind == FileKind::Code or f.kind == FileKind::Figure))
                    fileRow(f, 12.0f);
        }

        y += 6.0f;
        if (visible(y, rowH))
            painter.text("files.writer", 16.0f, y + 4.0f, "Writer", Dim, 3.0f, "ui-bold");
        y += rowH;
        for (const auto& f : files)
            if (f.kind == FileKind::Writer)
                fileRow(f, 12.0f);

        filesContent = y + filesScroll - y0;
    }

    void WriterSystem::layoutEditor(float y0, float y1)
    {
        float top = y0;
        const float lh = painter.lineHeight();
        const float editorW = width - FilesW - ConsoleW;
        if (diskBar)
        {
            painter.rect("disk.bg", FilesW, y0, editorW, BarH, AmberDark, 4.0f);
            painter.text("disk.text", FilesW + 12.0f, y0 + (BarH - lh) * 0.5f, "Changed on disk:", Ink, 5.0f);
            const float x = FilesW + 12.0f + painter.width("Changed on disk:") + 12.0f;
            button("disk.reload", x, y0 + 3.0f, 90.0f, BarH - 6.0f, "Reload", true, [this]() {
                if (auto e = editor())
                    if (auto onDisk = readFile(open.path))
                    {
                        e->setText(*onDisk);
                        known = *onDisk;
                        markers = countMarkers(known);
                    }
                diskBar = false;
            }, 5.0f);
            button("disk.keep", x + 100.0f, y0 + 3.0f, 110.0f, BarH - 6.0f, "Keep mine", true, [this]() {
                // What is on disk now counts as seen: the author's text goes over it, now when it
                // has nothing unsaved (saved during a command that then wrote the file), else at the next save
                if (auto onDisk = readFile(open.path))
                    known = *onDisk;
                diskBar = false;
                if (auto e = editor(); e and not e->dirty() and open.editable and writeFile(open.path, e->text()))
                    known = e->text();
            }, 5.0f);
            top += BarH;
        }

        if (auto ent = ecsRef->getEntity(editorId))
        {
            auto pos = ent->get<PositionComponent>();
            const float h = std::max(40.0f, y1 - StatusH - top);
            if (pos->x != FilesW) pos->setX(FilesW);
            if (pos->y != top) pos->setY(top);
            if (pos->width != editorW) pos->setWidth(editorW);
            if (pos->height != h) pos->setHeight(h);
        }

        // The status line
        const float sy = y1 - StatusH;
        painter.rect("status.bg", FilesW, sy, editorW, StatusH, Bar, 1.0f);
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        std::string status;
        if (hoverTitle)
            status = "engine " + paths.engine + " · site " + paths.site;
        else if (hasOpen)
        {
            auto e = editor();
            const bool dirty = e and e->dirty();
            status = open.label + " · ";
            if (showingDiff)
                status += "the proposal, as a diff (read-only)";
            else if (open.kind == FileKind::Draft)
                status += "read-only: keep this draft to edit it";
            else if (not open.editable)
                status += "read-only";
            else
                status += dirty ? "unsaved" : "saved";
            // A visual marker with a chosen figure is no longer a marker left
            int left = markers;
            if (open.kind == FileKind::Kept and app.article)
                for (const auto& c : app.article->chapters)
                    if (c.n == open.chapter)
                        for (const auto& f : c.figures)
                            if (f.chosen != 0)
                                --left;
            left = std::max(0, left);
            if (left > 0)
                status += " · " + std::to_string(left) + (left == 1 ? " marker left" : " markers left");
            status += " · line " + std::to_string(cursorLine + 1);
        }
        painter.text("status.text", FilesW + 12.0f, sy + (StatusH - slh) * 0.5f, painter.fit(status, editorW * 0.6f, "ui", Painter::SmallScale), Dim, 3.0f, "ui", Painter::SmallScale);
        if (not app.stateError.empty())
        {
            const std::string error = painter.fit(app.stateError, editorW * 0.38f, "ui", Painter::SmallScale);
            painter.text("status.error", FilesW + editorW - 12.0f - painter.width(error, "ui", Painter::SmallScale), sy + (StatusH - slh) * 0.5f, error, Red, 3.0f, "ui", Painter::SmallScale);
        }
    }

    void WriterSystem::openPreview()
    {
        if (not app.article)
            return;
        save();
        const std::string draft = hasOpen ? draftParam(open) : "";
        preview->open(previewUrl(slug, draft));
    }

}
