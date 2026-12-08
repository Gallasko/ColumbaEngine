#include "stdafx.h"

#include "overlaybackend.h"

#include <algorithm>
#include <vector>

namespace pg
{
    std::string normalizeRelativePath(const std::string& path)
    {
        if (isAbsolutePath(path))
            return path;

        std::vector<std::string> parts;
        std::string part;

        auto flush = [&parts, &part]() {
            if (part.empty() or part == ".")
            {
                // nothing to keep
            }
            else if (part == "..")
            {
                if (not parts.empty() and parts.back() != "..")
                    parts.pop_back();
                else
                    parts.push_back(part);
            }
            else
            {
                parts.push_back(part);
            }

            part.clear();
        };

        for (char c : path)
        {
            if (c == '/' or c == '\\')
                flush();
            else
                part += c;
        }

        flush();

        std::string result;

        for (const auto& p : parts)
        {
            if (not result.empty())
                result += "/";

            result += p;
        }

        return result;
    }

    OverlayFileBackend::OverlayFileBackend(const std::string& indexText, BundleReader reader) : reader(std::move(reader))
    {
        size_t start = 0;

        while (start <= indexText.size())
        {
            auto end = indexText.find('\n', start);

            if (end == std::string::npos)
                end = indexText.size();

            auto line = indexText.substr(start, end - start);

            if (not line.empty() and line.back() == '\r')
                line.pop_back();

            line = normalizeRelativePath(line);

            if (not line.empty())
                files.insert(line);

            start = end + 1;
        }
    }

    bool OverlayFileBackend::bundledFile(const std::string& normalized) const
    {
        return files.count(normalized) > 0;
    }

    bool OverlayFileBackend::bundledFolder(const std::string& normalized) const
    {
        // The root holds everything
        if (normalized.empty())
            return not files.empty();

        auto prefix = normalized + "/";
        auto it = files.lower_bound(prefix);

        return it != files.end() and it->compare(0, prefix.size(), prefix) == 0;
    }

    bool OverlayFileBackend::exists(const std::string& path)
    {
        if (isAbsolutePath(path))
            return desktop.exists(path);

        auto p = normalizeRelativePath(path);

        return desktop.exists(p.empty() ? "." : p) or bundledFile(p) or bundledFolder(p);
    }

    bool OverlayFileBackend::isFolder(const std::string& path)
    {
        if (isAbsolutePath(path))
            return desktop.isFolder(path);

        auto p = normalizeRelativePath(path);

        return desktop.isFolder(p.empty() ? "." : p) or bundledFolder(p);
    }

    std::optional<std::string> OverlayFileBackend::read(const std::string& path)
    {
        if (isAbsolutePath(path))
            return desktop.read(path);

        auto p = normalizeRelativePath(path);

        if (auto data = desktop.read(p))
            return data;

        if (bundledFile(p) and reader)
            return reader(p);

        return std::nullopt;
    }

    std::vector<std::string> OverlayFileBackend::list(const std::string& folder, bool recursive)
    {
        if (isAbsolutePath(folder))
            return desktop.list(folder, recursive);

        auto f = normalizeRelativePath(folder);
        auto prefix = f.empty() ? std::string() : f + "/";

        std::set<std::string> merged;

        for (auto& entry : desktop.list(f.empty() ? "." : f, recursive))
        {
            // The desktop joins the folder as given: "./name" for the root
            if (f.empty() and entry.compare(0, 2, "./") == 0)
                entry.erase(0, 2);

            merged.insert(std::move(entry));
        }

        if (bundledFolder(f))
        {
            for (auto it = files.lower_bound(prefix); it != files.end() and it->compare(0, prefix.size(), prefix) == 0; ++it)
            {
                auto rest = it->substr(prefix.size());
                auto slash = rest.find('/');

                if (recursive)
                    merged.insert(*it);
                else
                    merged.insert(prefix + (slash == std::string::npos ? rest : rest.substr(0, slash)));
            }
        }

        return std::vector<std::string>(merged.begin(), merged.end());
    }

    bool OverlayFileBackend::makeParents(const std::string& normalized)
    {
        auto slash = normalized.find_last_of('/');

        if (slash == std::string::npos)
            return true;

        return desktop.makeFolder(normalized.substr(0, slash));
    }

    bool OverlayFileBackend::write(const std::string& path, std::string_view data, WriteMode mode)
    {
        if (isAbsolutePath(path))
            return desktop.write(path, data, mode);

        auto p = normalizeRelativePath(path);

        if (p.empty() or not makeParents(p))
            return false;

        // An append to a shipped file starts from the shipped content, as a copy of it in the current directory
        if (mode == WriteMode::Append and not desktop.exists(p) and bundledFile(p) and reader)
        {
            if (auto shipped = reader(p))
                if (not desktop.write(p, *shipped, WriteMode::Truncate))
                    return false;
        }

        return desktop.write(p, data, mode);
    }

    bool OverlayFileBackend::makeFolder(const std::string& path)
    {
        if (isAbsolutePath(path))
            return desktop.makeFolder(path);

        auto p = normalizeRelativePath(path);

        return desktop.makeFolder(p.empty() ? "." : p);
    }

    bool OverlayFileBackend::remove(const std::string& path)
    {
        if (isAbsolutePath(path))
            return desktop.remove(path);

        auto p = normalizeRelativePath(path);

        return not p.empty() and desktop.remove(p);
    }

    bool OverlayFileBackend::copy(const std::string& from, const std::string& to)
    {
        auto data = read(from);

        if (not data)
            return false;

        return write(to, *data, WriteMode::Truncate);
    }
}
