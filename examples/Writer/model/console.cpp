#include "console.h"

namespace writer
{
    namespace
    {
        std::string textOf(const Json& json, const char* key)
        {
            if (json.contains(key) and json[key].is_string())
                return json[key].get<std::string>();
            return "";
        }

        std::vector<std::string> linesOf(const std::string& text)
        {
            std::vector<std::string> out;
            size_t start = 0;
            while (true)
            {
                const size_t end = text.find('\n', start);
                out.push_back(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
                if (end == std::string::npos)
                    return out;
                start = end + 1;
            }
        }

        // At most `limit` bytes, never cutting a UTF-8 code point
        std::string cutAt(const std::string& text, size_t limit)
        {
            if (text.size() <= limit)
                return text;
            size_t end = limit;
            while (end > 0 and (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
                end--;
            return text.substr(0, end);
        }
    }

    std::optional<Proposal> parseProposal(const Json& json)
    {
        if (not json.is_object() or not json.contains("id") or not json["id"].is_string())
            return std::nullopt;
        Proposal p;
        p.id = json["id"].get<std::string>();
        p.why = textOf(json, "why");
        if (json.contains("changes") and json["changes"].is_array())
            for (const auto& c : json["changes"])
                if (c.is_object())
                    p.changes.push_back({textOf(c, "file"), textOf(c, "before"), textOf(c, "after")});
        if (json.contains("dropped") and json["dropped"].is_array())
            for (const auto& d : json["dropped"])
                if (d.is_object())
                    p.dropped.push_back({textOf(d, "file"), textOf(d, "why")});
        return p;
    }

    std::optional<Conversation> parseConversation(const Json& json)
    {
        if (not json.is_object() or not json.contains("turns") or not json["turns"].is_array())
            return std::nullopt;
        Conversation c;
        for (const auto& t : json["turns"])
        {
            if (not t.is_object())
                return std::nullopt;
            c.turns.push_back({textOf(t, "request"), textOf(t, "reply"), textOf(t, "file"), textOf(t, "selection"), textOf(t, "outcome")});
        }
        if (json.contains("proposal"))
            c.pending = parseProposal(json["proposal"]);
        return c;
    }

    std::optional<std::string> askReply(const Json& json)
    {
        if (not json.is_object() or not json.contains("reply") or not json["reply"].is_string())
            return std::nullopt;
        return json["reply"].get<std::string>();
    }

    std::vector<std::string> askArgs(const std::string& slug, const std::string& request, const std::string& file, const std::optional<Selection>& selection)
    {
        std::vector<std::string> args{"ask", slug, request};
        if (file.empty())
            return args;
        args.insert(args.end(), {"--file", file});
        if (selection)
        {
            args.insert(args.end(), {"--from", std::to_string(selection->fromLine + 1) + ":" + std::to_string(selection->fromColumn),
                                     "--to", std::to_string(selection->toLine + 1) + ":" + std::to_string(selection->toColumn)});
        }
        return args;
    }

    std::vector<ConsoleLine> conversationLines(const Conversation& conversation, const std::string& running)
    {
        std::vector<ConsoleLine> out;
        const size_t turns = conversation.turns.size();
        for (size_t i = 0; i < turns; ++i)
        {
            const Turn& t = conversation.turns[i];
            const ConsoleLineKind kind = i + 1 == turns and running.empty() ? ConsoleLineKind::Last : ConsoleLineKind::Old;
            if (i > 0)
                out.push_back({"", ConsoleLineKind::Old});
            out.push_back({"You: " + t.request, kind});
            if (not t.selection.empty())
                out.push_back({"   about «" + linesOf(t.selection).front() + "»", kind});
            out.push_back({"Claude: " + t.reply, kind});
            if (not t.outcome.empty())
                out.push_back({"   (" + t.outcome + ")", kind});
        }
        if (not running.empty())
        {
            if (not out.empty())
                out.push_back({"", ConsoleLineKind::Old});
            out.push_back({"You: " + running, ConsoleLineKind::Last});
            out.push_back({"Claude is thinking…", ConsoleLineKind::Thinking});
        }
        if (out.empty())
            out.push_back({"Ask Claude about the article: change the plan, or select text in a chapter and ask for a rewrite, a cut or a move. Its changes come as a proposal you accept or reject.", ConsoleLineKind::Hint});
        return out;
    }

    std::string conversationText(const Conversation& conversation)
    {
        if (conversation.turns.empty())
            return "";
        std::string out;
        for (const auto& line : conversationLines(conversation, ""))
            out += (out.empty() ? "" : "\n") + line.text;
        return out;
    }

    std::string proposalText(const Proposal& proposal)
    {
        std::string out;
        for (const auto& c : proposal.changes)
        {
            if (not out.empty())
                out += "\n\n";
            out += c.file;
            for (const auto& line : linesOf(c.before))
                out += "\n- " + line;
            if (not c.after.empty())
                for (const auto& line : linesOf(c.after))
                    out += "\n+ " + line;
        }
        for (const auto& d : proposal.dropped)
            out += "\n\nnot proposed: " + d.file + ": " + d.why;
        return out;
    }

    std::string selectionLabel(const Selection& selection)
    {
        std::string text = selection.text;
        for (char& ch : text)
            if (ch == '\n' or ch == '\r' or ch == '\t')
                ch = ' ';
        std::string shown = cutAt(text, 40);
        if (shown.size() < text.size())
            shown += "…";
        const std::string where = selection.fromLine == selection.toLine
            ? "About line " + std::to_string(selection.fromLine + 1)
            : "About lines " + std::to_string(selection.fromLine + 1) + "–" + std::to_string(selection.toLine + 1);
        return where + ": «" + shown + "»";
    }

    std::vector<std::string> editedArgs(const std::string& slug, const FileEntry& file, bool outside)
    {
        std::vector<std::string> args;
        if (file.kind == FileKind::Plan or file.kind == FileKind::Kept or file.kind == FileKind::Code)
            args = {"edited", slug, file.rel};
        else if (file.kind == FileKind::Writer)
            args = {"edited", "-", file.path.substr(file.path.find_last_of('/') + 1)};
        else
            return {};
        if (outside)
            args.push_back("--outside");
        return args;
    }
}
