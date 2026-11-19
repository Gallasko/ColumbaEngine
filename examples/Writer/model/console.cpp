#include "console.h"

#include <algorithm>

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

    std::optional<ProposalView> parseProposalView(const Json& json)
    {
        if (not json.is_object() or not json.contains("proposal") or not json["proposal"].is_object())
            return std::nullopt;
        const Json& p = json["proposal"];
        if (not p.contains("id") or not p["id"].is_string())
            return std::nullopt;
        ProposalView view;
        view.id = p["id"].get<std::string>();
        view.why = textOf(p, "why");
        view.problem = textOf(p, "problem");
        if (p.contains("files") and p["files"].is_array())
            for (const auto& f : p["files"])
                if (f.is_object())
                    view.files.push_back({textOf(f, "file"), textOf(f, "current"), textOf(f, "applied")});
        return view;
    }

    std::vector<DiffLine> diffLines(const std::string& current, const std::string& applied)
    {
        const auto a = linesOf(current);
        const auto b = linesOf(applied);
        // The common head and tail stay out of the table
        size_t head = 0;
        while (head < a.size() and head < b.size() and a[head] == b[head])
            ++head;
        size_t tailA = a.size(), tailB = b.size();
        while (tailA > head and tailB > head and a[tailA - 1] == b[tailB - 1])
        {
            --tailA;
            --tailB;
        }
        const size_t n = tailA - head, m = tailB - head;
        // lcs[i][j]: the longest common lines of a[head+i..] and b[head+j..]
        std::vector<std::vector<size_t>> lcs(n + 1, std::vector<size_t>(m + 1, 0));
        for (size_t i = n; i-- > 0;)
            for (size_t j = m; j-- > 0;)
                lcs[i][j] = a[head + i] == b[head + j] ? lcs[i + 1][j + 1] + 1 : std::max(lcs[i + 1][j], lcs[i][j + 1]);

        std::vector<DiffLine> out;
        for (size_t i = 0; i < head; ++i)
            out.push_back({"  " + a[i], DiffKind::Same});
        size_t i = 0, j = 0;
        while (i < n or j < m)
        {
            if (i < n and j < m and a[head + i] == b[head + j])
            {
                out.push_back({"  " + a[head + i], DiffKind::Same});
                ++i;
                ++j;
            }
            else if (j >= m or (i < n and lcs[i + 1][j] >= lcs[i][j + 1]))
                out.push_back({"- " + a[head + i++], DiffKind::Removed});
            else
                out.push_back({"+ " + b[head + j++], DiffKind::Added});
        }
        for (size_t k = tailA; k < a.size(); ++k)
            out.push_back({"  " + a[k], DiffKind::Same});
        return out;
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

    std::vector<std::string> askArgs(const std::string& slug, const std::string& request, const std::string& file, const std::optional<Selection>& selection, const std::string& figure)
    {
        std::vector<std::string> args{"ask", slug, request};
        if (not file.empty())
        {
            args.insert(args.end(), {"--file", file});
            if (selection)
            {
                args.insert(args.end(), {"--from", std::to_string(selection->fromLine + 1) + ":" + std::to_string(selection->fromColumn),
                                         "--to", std::to_string(selection->toLine + 1) + ":" + std::to_string(selection->toColumn)});
            }
        }
        if (not figure.empty())
            args.insert(args.end(), {"--figure", figure});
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

    std::optional<std::string> markerAt(const std::vector<std::string>& lines, size_t line)
    {
        if (line >= lines.size())
            return std::nullopt;
        // The text and where the asked line starts and ends in it
        std::string text;
        size_t from = 0, to = 0;
        for (size_t i = 0; i < lines.size(); ++i)
        {
            if (i == line)
                from = text.size();
            text += lines[i];
            if (i == line)
                to = text.size();
            text += "\n";
        }
        size_t at = 0;
        while ((at = text.find("<!--", at)) != std::string::npos)
        {
            size_t end = text.find("-->", at + 4);
            size_t stop = end == std::string::npos ? text.find('\n', at) : end + 3;
            if (stop == std::string::npos)
                stop = text.size();
            const std::string content = text.substr(at + 4, (end == std::string::npos ? stop : end) - at - 4);
            if (at <= to and stop >= from)
            {
                // One line, spaces made one, as the tool's normalizeMarker
                std::string flat;
                for (char ch : content)
                {
                    const bool space = ch == ' ' or ch == '\t' or ch == '\r' or ch == '\n';
                    if (space and (flat.empty() or flat.back() == ' '))
                        continue;
                    flat += space ? ' ' : ch;
                }
                while (not flat.empty() and flat.back() == ' ')
                    flat.pop_back();
                if (flat.rfind("visual:", 0) == 0)
                {
                    std::string marker = flat.substr(7);
                    while (not marker.empty() and marker.front() == ' ')
                        marker.erase(marker.begin());
                    return marker;
                }
            }
            at = stop;
        }
        return std::nullopt;
    }

    const Figure* figureFor(const Chapter& chapter, const std::string& marker)
    {
        for (const auto& f : chapter.figures)
            if (f.marker == marker)
                return &f;
        return nullptr;
    }

    namespace
    {
        std::vector<std::string> markerWords(const std::string& marker)
        {
            std::string t;
            for (char ch : marker)
            {
                if (std::string(",.;:()'\"!?").find(ch) != std::string::npos)
                    t += ' ';
                else
                    t += static_cast<char>(ch >= 'A' and ch <= 'Z' ? ch - 'A' + 'a' : ch);
            }
            std::vector<std::string> out;
            size_t i = 0;
            while (i < t.size())
            {
                size_t end = t.find(' ', i);
                if (end == std::string::npos)
                    end = t.size();
                const std::string w = t.substr(i, end - i);
                if (not w.empty() and std::find(out.begin(), out.end(), w) == out.end())
                    out.push_back(w);
                i = end + 1;
            }
            return out;
        }
    }

    double markerLikeness(const std::string& a, const std::string& b)
    {
        const auto wa = markerWords(a);
        const auto wb = markerWords(b);
        const size_t most = std::max(wa.size(), wb.size());
        if (most == 0)
            return 0.0;
        size_t common = 0;
        for (const auto& w : wa)
            if (std::find(wb.begin(), wb.end(), w) != wb.end())
                ++common;
        return static_cast<double>(common) / static_cast<double>(most);
    }

    std::vector<const Figure*> detachedByLikeness(const std::vector<Figure>& detached, const std::string& marker, size_t most)
    {
        std::vector<const Figure*> out;
        for (const auto& f : detached)
            out.push_back(&f);
        std::stable_sort(out.begin(), out.end(), [&marker](const Figure* x, const Figure* y) {
            return markerLikeness(x->marker, marker) > markerLikeness(y->marker, marker);
        });
        if (out.size() > most)
            out.resize(most);
        return out;
    }

    std::vector<std::string> attachArgs(const std::string& slug, const std::string& id, int chapter, const std::string& marker)
    {
        return {"visual-attach", slug, id, std::to_string(chapter), "--marker", marker};
    }

    std::vector<std::string> detachArgs(const std::string& slug, const std::string& id)
    {
        return {"visual-detach", slug, id};
    }

    std::vector<std::string> editedArgs(const std::string& slug, const FileEntry& file, bool outside)
    {
        std::vector<std::string> args;
        if (file.kind == FileKind::Plan or file.kind == FileKind::Kept or file.kind == FileKind::Code or file.kind == FileKind::Figure)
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
