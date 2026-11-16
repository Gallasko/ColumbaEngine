#pragma once

#include "state.h"

#include <optional>
#include <string>
#include <vector>

// What the window shows, worked out from the app's state: the pipeline's chips and the main button
namespace writer
{
    enum class ChipKind { Done, Author, Running, Todo };

    struct Chip
    {
        std::string label;
        ChipKind kind = ChipKind::Todo;
        std::string opens;      // a path relative to the article folder, "posts", or "" for nothing
    };

    struct MainButton
    {
        std::string label;
        std::vector<std::string> args;
        bool enabled = false;
        std::string reason;     // why it is disabled, or what to do by hand
        std::string confirm;    // the question to ask before running, "" for none
    };

    struct AppState
    {
        std::optional<ArticleState> article;
        std::string stateError;                 // the last query's failure, "" when fine
        std::string openPath;                   // relative to the article folder ("chapters/01-guide.md"), "" for none
        bool busy = false;
        std::vector<std::string> runningArgs;   // the command running, when busy
    };

    struct Screen
    {
        std::vector<Chip> chips;
        MainButton main;
        // "Keep this draft" for the draft open in the editor, whatever the next step (pick --replace,
        // confirmed, over the author's own or edited text); disabled when no draft is open or the
        // main button already keeps it
        MainButton keepDraft;
        std::string title;
    };

    // "01" for 1
    std::string twoDigits(int n);

    Screen buildScreen(const AppState& app);

    // A `state` answer: the article replaced, or kept as it was with stateError saying why
    void applyQuery(AppState& app, int code, const std::string& output);
}
