#pragma once

#include "state.h"

#include <optional>
#include <string>
#include <vector>

// An article's files as the window lists them, what may be edited, the disk check and the autosave
namespace writer
{
    enum class FileKind { Plan, Kept, Draft, Code, Published, Posts, Writer };   // Writer: guide, voices, questions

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

    // Listed from disk: plan.md, plan-new.md; for each chapter of the plan its NN.md, its drafts
    // NN-<voice>.md (whatever the voice), code/NN.md; then the writer's guide.md, voices.md,
    // questions.md. A file that does not exist is not listed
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

    // Due 2 s after the last edit
    struct Autosave
    {
        void edited(double ms) { last = ms; }
        bool due(double ms) const { return last >= 0.0 and ms - last >= DelayMs; }
        void saved() { last = -1.0; }

        static constexpr double DelayMs = 2000.0;
        double last = -1.0;
    };

    // The question to ask before running args, "" for none (the pick over the author's text is
    // asked by the Keep this draft button itself)
    std::string confirmQuestion(const std::vector<std::string>& args, const ArticleState& state);

    // "Write my own": chapters/NN.md made empty when it does not exist; its path
    std::string writeMyOwn(const std::string& writerDir, const std::string& slug, int n);
}
