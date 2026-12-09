#include "state.h"

namespace writer
{
    namespace
    {
        // A string, or "" for null; none for anything else
        std::optional<std::string> textOrNull(const Json& value)
        {
            if (value.is_string())
                return value.get<std::string>();
            if (value.is_null())
                return std::string();
            return std::nullopt;
        }

        std::optional<NextStep> parseNext(const Json& json)
        {
            if (not json.is_object() or not json.contains("step") or not json["step"].is_string())
                return std::nullopt;
            NextStep next;
            next.step = json["step"].get<std::string>();
            if (json.contains("n") and json["n"].is_number_integer())
                next.n = json["n"].get<int>();
            if (json.contains("label") and json["label"].is_string())
                next.label = json["label"].get<std::string>();
            if (not json.contains("args") or not json["args"].is_array())
                return std::nullopt;
            for (const auto& arg : json["args"])
            {
                if (not arg.is_string())
                    return std::nullopt;
                next.args.push_back(arg.get<std::string>());
            }
            next.needsAuthor = json.value("needsAuthor", false);
            return next;
        }

        // A list of figures (a chapter's, or the detached ones); what is not one is skipped
        std::vector<Figure> parseFigures(const Json& json)
        {
            std::vector<Figure> out;
            if (not json.is_array())
                return out;
            for (const auto& f : json)
            {
                if (not f.is_object())
                    continue;
                Figure figure;
                figure.id = f.value("id", std::string());
                figure.marker = f.value("marker", std::string());
                if (f.contains("chosen") and f["chosen"].is_number_integer())
                    figure.chosen = f["chosen"].get<int>();
                if (f.contains("candidates") and f["candidates"].is_array())
                    for (const auto& c : f["candidates"])
                    {
                        if (not c.is_object())
                            continue;
                        FigureCandidate candidate;
                        candidate.n = c.value("n", 0);
                        candidate.kind = c.value("kind", std::string());
                        candidate.source = c.value("source", std::string());
                        if (c.contains("flags") and c["flags"].is_array())
                            for (const auto& flag : c["flags"])
                                if (flag.is_string())
                                    candidate.flags.push_back(flag.get<std::string>());
                        figure.candidates.push_back(candidate);
                    }
                out.push_back(figure);
            }
            return out;
        }

        std::optional<Chapter> parseChapter(const Json& json)
        {
            if (not json.is_object() or not json.contains("n") or not json["n"].is_number_integer())
                return std::nullopt;
            Chapter c;
            c.n = json["n"].get<int>();
            auto title = textOrNull(json.value("title", Json()));
            auto code = textOrNull(json.value("code", Json()));
            auto kept = textOrNull(json.value("kept", Json()));
            if (not title or not code or not kept)
                return std::nullopt;
            c.title = *title;
            c.code = *code;
            c.kept = *kept;

            if (not json.contains("files") or not json["files"].is_object())
                return std::nullopt;
            const Json& files = json["files"];
            c.hasKept = files.value("kept", false);
            c.hasCode = files.value("code", false);
            if (not files.contains("drafts") or not files["drafts"].is_array())
                return std::nullopt;
            for (const auto& voice : files["drafts"])
            {
                if (not voice.is_string())
                    return std::nullopt;
                c.drafts.push_back(voice.get<std::string>());
            }

            const Json edited = json.value("edited", Json());
            c.edited = edited.is_boolean() and edited.get<bool>();
            if (json.contains("markers") and json["markers"].is_number_integer())
                c.markers = json["markers"].get<int>();
            if (json.contains("instructions") and json["instructions"].is_string())
                c.instructions = json["instructions"].get<std::string>();
            c.planChanged = json.value("planChanged", false);
            if (json.contains("answers") and json["answers"].is_string())
                c.answers = json["answers"].get<std::string>();
            if (json.contains("figures"))
                c.figures = parseFigures(json["figures"]);
            return c;
        }
    }

    std::string stripAnsi(const std::string& text)
    {
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\x1b' and i + 1 < text.size() and text[i + 1] == '[')
            {
                size_t j = i + 2;
                while (j < text.size() and not (text[j] >= '@' and text[j] <= '~'))
                    ++j;
                i = j;
                continue;
            }
            out += text[i];
        }
        return out;
    }

    std::optional<Json> lastJsonLine(const std::string& output)
    {
        size_t end = output.size();
        while (end > 0)
        {
            size_t start = output.rfind('\n', end - 1);
            start = start == std::string::npos ? 0 : start + 1;
            const std::string line = output.substr(start, end - start);
            if (line.find_first_not_of(" \t\r") != std::string::npos)
            {
                Json parsed = Json::parse(line, nullptr, false);
                if (parsed.is_discarded())
                    return std::nullopt;
                return parsed;
            }
            if (start == 0)
                break;
            end = start - 1;
        }
        return std::nullopt;
    }

    bool commandFailed(int code, const std::string& output)
    {
        return code != 0 or stripAnsi(output).find("[Error]: Runtime error occurred") != std::string::npos;
    }

    std::optional<ArticleState> parseState(const Json& json)
    {
        if (not json.is_object())
            return std::nullopt;
        ArticleState state;
        auto slug = textOrNull(json.value("slug", Json(1)));
        auto title = textOrNull(json.value("title", Json(1)));
        auto theme = textOrNull(json.value("theme", Json()));
        if (not slug or slug->empty() or not title or not theme)
            return std::nullopt;
        state.slug = *slug;
        state.title = *title;
        state.theme = *theme;

        if (not json.contains("chapters") or not json["chapters"].is_array())
            return std::nullopt;
        for (const auto& c : json["chapters"])
        {
            auto chapter = parseChapter(c);
            if (not chapter)
                return std::nullopt;
            state.chapters.push_back(*chapter);
        }
        if (json.contains("detached"))
            state.detached = parseFigures(json["detached"]);

        const Json published = json.value("published", Json());
        if (published.is_object())
        {
            state.published = true;
            state.publishedPath = published.value("path", std::string());
        }
        if (json.contains("posts") and json["posts"].is_number_integer())
            state.posts = json["posts"].get<int>();

        if (not json.contains("next"))
            return std::nullopt;
        auto next = parseNext(json["next"]);
        if (not next)
            return std::nullopt;
        state.next = *next;
        return state;
    }

    std::optional<std::vector<ArticleEntry>> parseArticles(const Json& json)
    {
        if (not json.is_array())
            return std::nullopt;
        std::vector<ArticleEntry> entries;
        for (const auto& a : json)
        {
            if (not a.is_object() or not a.contains("slug") or not a["slug"].is_string())
                return std::nullopt;
            ArticleEntry entry;
            entry.slug = a["slug"].get<std::string>();
            entry.title = textOrNull(a.value("title", Json())).value_or(entry.slug);
            if (entry.title.empty())
                entry.title = entry.slug;
            if (a.contains("next"))
                if (auto next = parseNext(a["next"]))
                    entry.next = *next;
            if (a.contains("chapters") and a["chapters"].is_number_integer())
                entry.chapters = a["chapters"].get<int>();
            if (a.contains("kept") and a["kept"].is_number_integer())
                entry.kept = a["kept"].get<int>();
            entry.published = a.contains("published") and a["published"].is_boolean() and a["published"].get<bool>();
            entries.push_back(entry);
        }
        return entries;
    }

    std::optional<std::vector<Idea>> parseIdeas(const Json& json)
    {
        if (not json.is_object() or not json.contains("ideas") or not json["ideas"].is_array())
            return std::nullopt;
        std::vector<Idea> ideas;
        for (const auto& i : json["ideas"])
        {
            if (not i.is_object() or not i.contains("id") or not i["id"].is_number_integer())
                return std::nullopt;
            Idea idea;
            idea.id = i["id"].get<int>();
            idea.title = textOrNull(i.value("title", Json())).value_or("");
            idea.question = textOrNull(i.value("question", Json())).value_or("");
            idea.why = textOrNull(i.value("why", Json())).value_or("");
            idea.theme = textOrNull(i.value("theme", Json())).value_or("");
            idea.status = textOrNull(i.value("status", Json())).value_or("");
            idea.slug = textOrNull(i.value("slug", Json())).value_or("");
            idea.notes = textOrNull(i.value("notes", Json())).value_or("");
            idea.story = i.contains("story") and i["story"].is_boolean() and i["story"].get<bool>();
            if (i.contains("sources") and i["sources"].is_array())
                for (const auto& source : i["sources"])
                    if (source.is_string())
                        idea.sources.push_back(source.get<std::string>());
            ideas.push_back(idea);
        }
        return ideas;
    }
}
