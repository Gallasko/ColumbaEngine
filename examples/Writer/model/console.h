#pragma once

#include "files.h"
#include "state.h"

#include <optional>
#include <string>
#include <vector>

// The article's console: the conversation with Claude, the proposal waiting for the author, the
// selection a request is about, and the `article` commands that carry them
namespace writer
{
    struct Change { std::string file, before, after; };
    struct Dropped { std::string file, why; };

    struct Proposal
    {
        std::string id, why;
        std::vector<Change> changes;
        std::vector<Dropped> dropped;      // what Claude asked that the tool did not keep, and why
    };

    // outcome: accepted, rejected, superseded, failed, pending, or "" (no proposal)
    struct Turn { std::string request, reply, file, selection, outcome; };

    struct Conversation
    {
        std::vector<Turn> turns;
        std::optional<Proposal> pending;
    };

    // Text selected in the editor: 0-based lines, byte columns (as TextBuffer has them)
    struct Selection
    {
        std::string file;
        size_t fromLine = 0, fromColumn = 0, toLine = 0, toColumn = 0;
        std::string text;
    };

    // `proposal --json`: the pending proposal and what it makes of each file (problem: why it
    // cannot be applied now, "" when it can)
    struct ProposalFile { std::string file, current, applied; };
    struct ProposalView
    {
        std::string id, why, problem;
        std::vector<ProposalFile> files;
    };
    std::optional<ProposalView> parseProposalView(const Json& json);

    // A file and what a proposal makes of it as a git diff, line by line: "- " removed, "+ " added,
    // "  " the same
    enum class DiffKind { Same, Removed, Added };
    struct DiffLine { std::string text; DiffKind kind; };
    std::vector<DiffLine> diffLines(const std::string& current, const std::string& applied);

    // `conversation --json`
    std::optional<Conversation> parseConversation(const Json& json);
    // A proposal object; none for null or anything else
    std::optional<Proposal> parseProposal(const Json& json);
    // The reply of `ask`'s last line
    std::optional<std::string> askReply(const Json& json);

    // {"ask", slug, request} [--file F] [--from L:C --to L:C] [--figure NN-k], L 1-based; the
    // figure: the one whose marker the cursor is on, for Claude to see and fix
    std::vector<std::string> askArgs(const std::string& slug, const std::string& request, const std::string& file, const std::optional<Selection>& selection, const std::string& figure = "");

    // Plain text (the box shows Markdown's markers): per turn "You: …", "   about «selection»",
    // "Claude: …", "   (outcome)"; turns apart by a blank line
    std::string conversationText(const Conversation& conversation);
    // The console's lines with what each is: the turns before the last one greyed (Old), the last
    // as it is (Last); while a request runs (`running`: its text) every turn is old, the request is
    // the last and "Claude is thinking…" its own kind; with no turn and none running, the hint
    enum class ConsoleLineKind { Old, Last, Thinking, Hint };
    struct ConsoleLine { std::string text; ConsoleLineKind kind; };
    std::vector<ConsoleLine> conversationLines(const Conversation& conversation, const std::string& running);

    // Per change its file, "- " old lines, "+ " new lines; then "not proposed: file: why"
    std::string proposalText(const Proposal& proposal);
    // "About lines 12–15: «first 40 bytes…»" (one line: "About line 3: …")
    std::string selectionLabel(const Selection& selection);

    // The visual marker (its text made one line, as the tool makes it) that line `line` is in;
    // none when it is in none
    std::optional<std::string> markerAt(const std::vector<std::string>& lines, size_t line);
    // The chapter's figure for a marker, by its text; null when it has none
    const Figure* figureFor(const Chapter& chapter, const std::string& marker);
    // How alike two markers are, as the tool counts it: the share of the longer one's words (each
    // once, lower case, punctuation off) that both hold, 0 to 1
    double markerLikeness(const std::string& a, const std::string& b);
    // The detached figures to offer on a marker, the most alike first, at most `most`
    std::vector<const Figure*> detachedByLikeness(const std::vector<Figure>& detached, const std::string& marker, size_t most);
    std::vector<std::string> attachArgs(const std::string& slug, const std::string& id, int chapter, const std::string& marker);
    std::vector<std::string> detachArgs(const std::string& slug, const std::string& id);

    // `edited` for a file the history keeps (plan, chapters, code; the writer's own under "-");
    // empty for the others
    std::vector<std::string> editedArgs(const std::string& slug, const FileEntry& file, bool outside);
}
