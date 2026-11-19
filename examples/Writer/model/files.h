#pragma once

#include "state.h"

#include <optional>
#include <string>
#include <vector>

// An article's files as the window lists them, what may be edited, the disk check and the autosave
namespace writer
{
    enum class FileKind { Plan, Kept, Draft, Code, Published, Posts, Writer, Figure };   // Writer: guide, voices, questions; Figure: a figure's description

    struct FileEntry
    {
        std::string label;
        std::string path;           // absolute
        std::string rel;            // relative to the article folder ("chapters/01-guide.md"), "" for the writer's own files
        FileKind kind = FileKind::Plan;
        int chapter = 0;
        std::string voice;          // a draft's
        bool editable = false;
    };

    // Listed from disk: plan.md, plan-new.md, rules.md (the article's own writing rules); for each
    // chapter of the plan its NN.md, its drafts NN-<voice>.md (whatever the voice), code/NN.md; then
    // the writer's guide.md, voices.md, questions.md. A file that does not exist is not listed
    std::vector<FileEntry> articleFiles(const std::string& writerDir, const ArticleState& state);

    bool isEditable(FileKind kind);

    // "01-guide" for a draft, "" for anything else
    std::string draftParam(const FileEntry& file);

    // http://localhost:4321/preview/<slug>/, with ?draft=<draft> when given
    std::string previewUrl(const std::string& slug, const std::string& draft);

    std::optional<std::string> readFile(const std::string& path);
    bool writeFile(const std::string& path, const std::string& text);     // through <path>.tmp, then renamed

    enum class DiskVerdict { Same, Reload, Ask };
    // The file open in the editor against what is on disk now (none: removed). savedDuringCommand:
    // the author saved it while a command ran, so a change now may be the command writing over it
    DiskVerdict diskVerdict(const std::string& known, const std::optional<std::string>& onDisk, bool dirty, bool savedDuringCommand = false);

    // Due 2 s after the last edit (delayMs: another delay)
    struct Autosave
    {
        void edited(double ms) { last = ms; }
        bool due(double ms) const { return last >= 0.0 and ms - last >= delayMs; }
        void saved() { last = -1.0; }

        static constexpr double DelayMs = 2000.0;
        double delayMs = DelayMs;
        double last = -1.0;
    };

    // The preview follows the author's typing: the unsaved text of the plan or of a chapter is
    // copied to <article>/.live/<rel>, which the preview shows while it is newer than the file.
    // liveRel: plan.md or chapters/NN.md, "" for the files the preview does not show
    std::string liveRel(const FileEntry& file);
    bool writeLive(const std::string& articleDir, const std::string& rel, const std::string& text);
    void removeLive(const std::string& articleDir, const std::string& rel);

    // The question to ask before running args, "" for none (the pick over the author's text is
    // asked by the Keep this draft button itself)
    std::string confirmQuestion(const std::vector<std::string>& args, const ArticleState& state);

    // A draft asks for the author's instructions first: the bar's question for args, "" when
    // args are not a draft
    std::string instructionsQuestion(const std::vector<std::string>& args);
    // The instructions the chapter of a draft's args was last drafted with
    std::string lastInstructions(const std::vector<std::string>& args, const ArticleState& state);
    // args with the instructions after them, trimmed (none when blank); a leading space keeps text
    // starting with "--" from being read as an option (the tool trims it)
    std::vector<std::string> withInstructions(std::vector<std::string> args, const std::string& instructions);

    // "Write my own": chapters/NN.md made empty when it does not exist; its path
    std::string writeMyOwn(const std::string& writerDir, const std::string& slug, int n);
}
