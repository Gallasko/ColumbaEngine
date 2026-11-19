#include "files.h"

#include "screen.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace writer
{
    namespace
    {
        bool isVoice(const std::string& voice)
        {
            if (voice.empty())
                return false;
            for (char c : voice)
                if (not (std::islower(static_cast<unsigned char>(c)) or std::isdigit(static_cast<unsigned char>(c)) or c == '-'))
                    return false;
            return true;
        }

        FileEntry entry(const fs::path& path, const std::string& rel, const std::string& label, FileKind kind, int chapter = 0, const std::string& voice = "")
        {
            FileEntry e;
            e.path = path.string();
            e.rel = rel;
            e.label = label;
            e.kind = kind;
            e.chapter = chapter;
            e.voice = voice;
            e.editable = isEditable(kind);
            return e;
        }

        bool isFile(const fs::path& path)
        {
            std::error_code error;
            return fs::is_regular_file(path, error);
        }
    }

    std::vector<FileEntry> articleFiles(const std::string& writerDir, const ArticleState& state)
    {
        std::vector<FileEntry> files;
        const fs::path dir = fs::path(writerDir) / "articles" / state.slug;

        for (const char* name : {"plan.md", "plan-new.md", "rules.md"})
            if (isFile(dir / name))
                files.push_back(entry(dir / name, name, name, FileKind::Plan));

        // The drafts on disk, by chapter, whatever voices.md says now
        std::vector<std::string> names;
        std::error_code error;
        for (const auto& item : fs::directory_iterator(dir / "chapters", error))
            if (item.is_regular_file(error))
                names.push_back(item.path().filename().string());
        std::sort(names.begin(), names.end());

        for (const auto& chapter : state.chapters)
        {
            const std::string nn = twoDigits(chapter.n);
            const std::string kept = "chapters/" + nn + ".md";
            if (isFile(dir / kept))
                files.push_back(entry(dir / kept, kept, nn + ".md", FileKind::Kept, chapter.n));

            for (const auto& name : names)
            {
                if (name.size() <= nn.size() + 4 or name.compare(0, nn.size() + 1, nn + "-") != 0 or name.compare(name.size() - 3, 3, ".md") != 0)
                    continue;
                const std::string voice = name.substr(nn.size() + 1, name.size() - nn.size() - 4);
                if (isVoice(voice))
                    files.push_back(entry(dir / "chapters" / name, "chapters/" + name, name, FileKind::Draft, chapter.n, voice));
            }

            const std::string code = "code/" + nn + ".md";
            if (isFile(dir / code))
                files.push_back(entry(dir / code, code, code, FileKind::Code, chapter.n));

            // The figures' descriptions drawn by the tool, to edit by hand
            for (const auto& figure : chapter.figures)
                for (const auto& candidate : figure.candidates)
                {
                    const std::string rel = "visuals/" + figure.id + "/" + std::to_string(candidate.n) + ".json";
                    if (candidate.source == "pgscript" and isFile(dir / rel))
                        files.push_back(entry(dir / rel, rel, "figure " + figure.id + "/" + std::to_string(candidate.n) + ".json", FileKind::Figure, chapter.n));
                }
        }

        for (const char* name : {"guide.md", "voices.md", "questions.md"})
            if (isFile(fs::path(writerDir) / name))
                files.push_back(entry(fs::path(writerDir) / name, "", name, FileKind::Writer));

        return files;
    }

    bool isEditable(FileKind kind)
    {
        return kind == FileKind::Plan or kind == FileKind::Kept or kind == FileKind::Code or kind == FileKind::Writer or kind == FileKind::Figure;
    }

    std::string draftParam(const FileEntry& file)
    {
        if (file.kind != FileKind::Draft)
            return "";
        return twoDigits(file.chapter) + "-" + file.voice;
    }

    std::string previewUrl(const std::string& slug, const std::string& draft)
    {
        std::string url = "http://localhost:4321/preview/" + slug + "/";
        if (not draft.empty())
            url += "?draft=" + draft;
        return url;
    }

    std::optional<std::string> readFile(const std::string& path)
    {
        if (not isFile(path))
            return std::nullopt;
        std::ifstream in(path, std::ios::binary);
        if (not in)
            return std::nullopt;
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    bool writeFile(const std::string& path, const std::string& text)
    {
        const std::string temporary = path + ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (not out)
                return false;
            out << text;
            if (not out.flush())
                return false;
        }
        std::error_code error;
        fs::rename(temporary, path, error);
        if (error)
        {
            fs::remove(temporary, error);
            return false;
        }
        return true;
    }

    std::string liveRel(const FileEntry& file)
    {
        if (file.kind == FileKind::Plan and file.rel == "plan.md")
            return file.rel;
        if (file.kind == FileKind::Kept)
            return file.rel;
        return "";
    }

    bool writeLive(const std::string& articleDir, const std::string& rel, const std::string& text)
    {
        const fs::path path = fs::path(articleDir) / ".live" / rel;
        std::error_code error;
        fs::create_directories(path.parent_path(), error);
        return writeFile(path.string(), text);
    }

    void removeLive(const std::string& articleDir, const std::string& rel)
    {
        std::error_code error;
        fs::remove(fs::path(articleDir) / ".live" / rel, error);
    }

    DiskVerdict diskVerdict(const std::string& known, const std::optional<std::string>& onDisk, bool dirty, bool savedDuringCommand)
    {
        if (not onDisk)
            return dirty ? DiskVerdict::Ask : DiskVerdict::Same;
        if (*onDisk == known)
            return DiskVerdict::Same;
        return dirty or savedDuringCommand ? DiskVerdict::Ask : DiskVerdict::Reload;
    }

    std::string confirmQuestion(const std::vector<std::string>& args, const ArticleState& state)
    {
        if (args.size() == 3 and args[0] == "code")
        {
            for (const auto& chapter : state.chapters)
                if (std::to_string(chapter.n) == args[2] and chapter.hasCode)
                    return "Find the code again for chapter " + args[2] + "? code/" + twoDigits(chapter.n) + ".md is written anew.";
        }
        return "";
    }

    std::string instructionsQuestion(const std::vector<std::string>& args)
    {
        if (args.size() < 3 or args[0] != "draft")
            return "";
        const bool again = std::find(args.begin() + 3, args.end(), "--again") != args.end();
        return "Instructions for chapter " + args[2] + "'s drafts (optional)" + (again ? " \u00b7 its drafts are written anew" : "");
    }

    std::string lastInstructions(const std::vector<std::string>& args, const ArticleState& state)
    {
        if (args.size() < 3 or args[0] != "draft")
            return "";
        for (const auto& chapter : state.chapters)
            if (std::to_string(chapter.n) == args[2])
                return chapter.instructions;
        return "";
    }

    std::vector<std::string> withInstructions(std::vector<std::string> args, const std::string& instructions)
    {
        const size_t first = instructions.find_first_not_of(" \t\r\n");
        if (first == std::string::npos)
            return args;
        std::string text = instructions.substr(first, instructions.find_last_not_of(" \t\r\n") - first + 1);
        if (text.compare(0, 2, "--") == 0)
            text = " " + text;
        args.push_back(text);
        return args;
    }

    std::string writeMyOwn(const std::string& writerDir, const std::string& slug, int n)
    {
        const fs::path dir = fs::path(writerDir) / "articles" / slug / "chapters";
        std::error_code error;
        fs::create_directories(dir, error);
        const fs::path path = dir / (twoDigits(n) + ".md");
        if (not fs::exists(path, error))
            std::ofstream(path, std::ios::binary);
        return path.string();
    }
}
