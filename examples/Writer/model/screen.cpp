#include "screen.h"

#include <cctype>

namespace writer
{
    namespace
    {
        std::string capitalised(std::string text)
        {
            if (not text.empty())
                text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
            return text;
        }

        struct OpenDraft
        {
            int n = 0;
            std::string voice;
        };

        // "chapters/01-guide.md" → {1, "guide"}; none for anything that is not a draft
        std::optional<OpenDraft> draftOf(const std::string& path)
        {
            const std::string prefix = "chapters/";
            if (path.size() < prefix.size() + 7 or path.compare(0, prefix.size(), prefix) != 0)
                return std::nullopt;
            const std::string name = path.substr(prefix.size());
            if (not std::isdigit(static_cast<unsigned char>(name[0])) or not std::isdigit(static_cast<unsigned char>(name[1])) or name[2] != '-')
                return std::nullopt;
            if (name.size() < 7 or name.compare(name.size() - 3, 3, ".md") != 0)
                return std::nullopt;
            const std::string voice = name.substr(3, name.size() - 6);
            if (voice.empty())
                return std::nullopt;
            for (char c : voice)
                if (not (std::islower(static_cast<unsigned char>(c)) or std::isdigit(static_cast<unsigned char>(c)) or c == '-'))
                    return std::nullopt;
            return OpenDraft{std::stoi(name.substr(0, 2)), voice};
        }

        bool runs(const AppState& app, const std::string& command)
        {
            return app.busy and not app.runningArgs.empty() and app.runningArgs[0] == command;
        }

        bool runsChapter(const AppState& app, const std::string& slug, int n)
        {
            return app.busy and app.runningArgs.size() >= 3 and app.runningArgs[1] == slug and app.runningArgs[2] == std::to_string(n);
        }

        const Chapter* chapterOf(const ArticleState& article, int n)
        {
            for (const auto& c : article.chapters)
                if (c.n == n)
                    return &c;
            return nullptr;
        }

        MainButton mainButton(const AppState& app, const ArticleState& article)
        {
            const NextStep& next = article.next;
            MainButton main;

            if (next.step == "pick" and next.needsAuthor)
            {
                main.label = "Keep this draft";
                auto open = draftOf(app.openPath);
                if (open and open->n == next.n)
                {
                    main.args = next.args;
                    main.args.push_back(open->voice);
                    main.enabled = true;
                }
                else
                    main.reason = "open a draft to keep it";
            }
            else if (next.step == "write")
            {
                main.label = "Edit chapters/" + twoDigits(next.n) + ".md";
                main.reason = "write the chapter, then keep it";
            }
            else
            {
                main.label = capitalised(next.label);
                main.args = next.args;
                main.enabled = not next.args.empty();
            }

            if (app.busy and main.enabled)
            {
                main.enabled = false;
                main.reason = "a command is running";
            }
            return main;
        }

        MainButton keepDraftButton(const AppState& app, const ArticleState& article, const MainButton& main)
        {
            MainButton keep;
            keep.label = "Keep this draft";
            auto open = draftOf(app.openPath);
            const Chapter* chapter = open ? chapterOf(article, open->n) : nullptr;
            if (not chapter)
            {
                keep.reason = "open a draft to keep it";
                return keep;
            }

            keep.args = {"pick", article.slug, std::to_string(open->n), open->voice};
            if (main.args == keep.args)
            {
                keep.reason = "the main button keeps it";
                return keep;
            }

            if (chapter->hasKept and (chapter->kept == "mine" or chapter->edited))
            {
                keep.args.push_back("--replace");
                keep.confirm = "Chapter " + std::to_string(open->n) + (chapter->kept == "mine" ? " holds your own text" : " holds your edits")
                    + ": put the " + open->voice + " draft over it?";
            }
            keep.enabled = true;
            if (app.busy)
            {
                keep.enabled = false;
                keep.reason = "a command is running";
            }
            return keep;
        }
    }

    std::string twoDigits(int n)
    {
        return (n < 10 ? "0" : "") + std::to_string(n);
    }

    Screen buildScreen(const AppState& app)
    {
        Screen screen;
        if (not app.article)
        {
            screen.main.label = "Open an article";
            screen.main.reason = app.stateError;
            screen.keepDraft.label = "Keep this draft";
            return screen;
        }
        const ArticleState& article = *app.article;
        const NextStep& next = article.next;
        screen.title = article.title;

        screen.chips.push_back({"Plan", runs(app, "plan") ? ChipKind::Running : ChipKind::Done, "plan.md"});

        for (const auto& c : article.chapters)
        {
            Chip chip;
            chip.label = std::to_string(c.n) + ". " + (c.planChanged ? "plan changed · " : "") + c.title;
            if (c.hasKept)
                chip.opens = "chapters/" + twoDigits(c.n) + ".md";
            else if (not c.drafts.empty())
                chip.opens = "chapters/" + twoDigits(c.n) + "-" + c.drafts[0] + ".md";

            if (runsChapter(app, article.slug, c.n))
                chip.kind = ChipKind::Running;
            else if (next.n == c.n and (next.needsAuthor or next.step == "write"))
                chip.kind = ChipKind::Author;
            else if (not c.kept.empty())
                chip.kind = ChipKind::Done;
            else
                chip.kind = ChipKind::Todo;
            screen.chips.push_back(chip);
        }

        Chip stitch{"Stitch", ChipKind::Todo, article.published ? article.publishedPath : ""};
        if (runs(app, "stitch"))
            stitch.kind = ChipKind::Running;
        else if (article.published and next.step != "stitch")
            stitch.kind = ChipKind::Done;
        screen.chips.push_back(stitch);

        Chip share{"Share", ChipKind::Todo, article.posts > 0 ? "posts" : ""};
        if (runs(app, "share"))
            share.kind = ChipKind::Running;
        else if (article.posts > 0)
            share.kind = ChipKind::Done;
        screen.chips.push_back(share);

        screen.main = mainButton(app, article);
        screen.keepDraft = keepDraftButton(app, article, screen.main);
        return screen;
    }

    void applyQuery(AppState& app, int code, const std::string& output)
    {
        std::optional<ArticleState> state;
        if (not commandFailed(code, output))
            if (auto json = lastJsonLine(output))
                state = parseState(*json);

        if (state)
        {
            app.article = std::move(state);
            app.stateError.clear();
            return;
        }

        // The reason: the last line it printed, else its exit code
        const std::string text = stripAnsi(output);
        std::string last;
        size_t end = text.size();
        while (end > 0 and last.empty())
        {
            size_t start = text.rfind('\n', end - 1);
            start = start == std::string::npos ? 0 : start + 1;
            std::string line = text.substr(start, end - start);
            if (line.find_first_not_of(" \t\r") != std::string::npos and line.find("Runtime error occurred") == std::string::npos)
                last = line;
            if (start == 0)
                break;
            end = start - 1;
        }
        app.stateError = last.empty() ? "the state could not be read (exit " + std::to_string(code) + ")" : last;
    }
}
