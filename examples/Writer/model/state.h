#pragma once

#include "Helpers/json.hpp"

#include <optional>
#include <string>
#include <vector>

// What the `article` tool says, read from its JSON (tools/writer/lib/state.pg, ideas.pg)
namespace writer
{
    using Json = nlohmann::ordered_json;

    struct NextStep
    {
        std::string step;                   // plan, draft, pick, mine, write, stitch, share, done
        int n = 0;                          // the chapter, 0 for none
        std::string label;
        std::vector<std::string> args;      // the command; empty for a step done by hand
        bool needsAuthor = false;
    };

    // A figure for a visual marker (the tool's visuals/<id>/), its candidates and the one chosen
    struct FigureCandidate
    {
        int n = 0;
        std::string kind, source;               // bar, line, flow, svg, image; pgscript, claude, file
        std::vector<std::string> flags;
    };

    struct Figure
    {
        std::string id, marker;
        int chosen = 0;                         // 0: none
        std::vector<FigureCandidate> candidates;
    };

    struct Chapter
    {
        int n = 0;
        std::string title, code;
        std::string answers;                      // the question it answers, from the plan
        bool hasKept = false, hasCode = false;    // chapters/NN.md, code/NN.md exist
        std::vector<std::string> drafts;          // the voices drafted
        std::string kept;                         // "" (not kept), "mine" or the voice kept
        bool edited = false;
        int markers = 0;
        std::string instructions;                 // the author's, for the last drafts ("" for none)
        bool planChanged = false;                 // its part of the plan changed since it was kept
        std::vector<Figure> figures;              // those whose marker is in its text now
    };

    struct ArticleState
    {
        std::string slug, title, theme;
        std::vector<Chapter> chapters;
        std::vector<Figure> detached;             // those no marker holds, under the marker they had
        bool published = false;
        std::string publishedPath;
        int posts = 0;
        NextStep next;
    };

    struct ArticleEntry
    {
        std::string slug, title;
        NextStep next;
        int chapters = 0, kept = 0;     // the plan's chapters, those whose kept file has text
        bool published = false;
    };

    struct Idea
    {
        int id = 0;
        std::string title, question, why, theme, status, slug;
        std::string notes;                  // the author's
        bool story = false;                 // `article story` wrote its story.md
        std::vector<std::string> sources;
    };

    // Colour codes (ESC [ ... m) taken out of a line the engine printed
    std::string stripAnsi(const std::string& text);

    // A query's answer: its last non-empty line, parsed; none when it is not JSON
    std::optional<Json> lastJsonLine(const std::string& output);

    // A command failed: its exit code, or a runtime error printed (the engine exits 0 on one)
    bool commandFailed(int code, const std::string& output);

    // None when a field is missing or of the wrong type
    std::optional<ArticleState> parseState(const Json& json);
    std::optional<std::vector<ArticleEntry>> parseArticles(const Json& json);
    std::optional<std::vector<Idea>> parseIdeas(const Json& json);      // the object ideas.json holds
}
