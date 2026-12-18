#include "targz.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include <zlib.h>

namespace pg
{
    namespace fs = std::filesystem;

    namespace
    {
        struct Entry
        {
            std::string name;   // with '/' separators, a directory ends with '/'
            fs::path source;
            bool directory = false;
            bool executable = false;
            std::uintmax_t size = 0;
        };

        // value as octal digits in a field of `width` bytes: zero padded, ending with a NUL
        void putOctal(char* field, std::size_t width, std::uintmax_t value)
        {
            for (std::size_t i = width - 1; i-- > 0;)
            {
                field[i] = static_cast<char>('0' + (value & 7));
                value >>= 3;
            }

            field[width - 1] = '\0';
        }

        // Splits a name over 100 bytes at a '/' into the prefix (at most 155 bytes) and the name (at most 100)
        bool splitName(const std::string& full, std::string& prefix, std::string& name)
        {
            if (full.size() <= 100)
            {
                prefix.clear();
                name = full;
                return true;
            }

            // The last '/' that leaves both parts within their fields, a trailing '/' of a directory stays in the name
            for (std::size_t at = full.size() - 1; at > 0; --at)
            {
                if (full[at] != '/' or at == full.size() - 1)
                    continue;

                if (at <= 155 and full.size() - at - 1 <= 100)
                {
                    prefix = full.substr(0, at);
                    name = full.substr(at + 1);
                    return true;
                }
            }

            return false;
        }

        std::string header(const Entry& entry, std::vector<char>& block)
        {
            std::string prefix, name;

            if (not splitName(entry.name, prefix, name))
                return "the path " + entry.name + " is too long for a tar archive";

            block.assign(512, '\0');
            char* h = block.data();

            std::memcpy(h, name.data(), name.size());
            putOctal(h + 100, 8, entry.directory or entry.executable ? 0755 : 0644);
            putOctal(h + 108, 8, 0);
            putOctal(h + 116, 8, 0);
            putOctal(h + 124, 12, entry.directory ? 0 : entry.size);
            putOctal(h + 136, 12, 0);
            std::memset(h + 148, ' ', 8);
            h[156] = entry.directory ? '5' : '0';
            std::memcpy(h + 257, "ustar", 5);   // "ustar" then a NUL
            std::memcpy(h + 263, "00", 2);
            std::memcpy(h + 265, "root", 4);
            std::memcpy(h + 297, "root", 4);
            std::memcpy(h + 345, prefix.data(), prefix.size());

            unsigned sum = 0;

            for (const char c : block)
                sum += static_cast<unsigned char>(c);

            // Six octal digits, a NUL and a space
            putOctal(h + 148, 7, sum);
            h[155] = ' ';

            return "";
        }

        bool write(gzFile file, const char* data, std::size_t size)
        {
            return size == 0 or gzwrite(file, data, static_cast<unsigned>(size)) == static_cast<int>(size);
        }
    }

    std::string writeTarGz(const fs::path& folder, const std::string& rootName, const fs::path& archive, const std::string& executable)
    {
        std::error_code error;
        std::vector<Entry> entries;

        entries.push_back({rootName + "/", folder, true, false, 0});

        for (auto it = fs::recursive_directory_iterator(folder, error); not error and it != fs::recursive_directory_iterator(); it.increment(error))
        {
            Entry entry;
            entry.source = it->path();
            entry.name = rootName + "/" + fs::relative(it->path(), folder).generic_u8string();
            entry.directory = it->is_directory(error);

            if (error)
                break;

            if (entry.directory)
                entry.name += '/';
            else
            {
                entry.size = it->file_size(error);
                entry.executable = fs::relative(it->path(), folder).generic_u8string() == fs::path(executable).generic_u8string();
            }

            entries.push_back(entry);
        }

        if (error)
            return "cannot read " + folder.string() + ": " + error.message();

        // Sorted by the name, so a directory is before what it holds
        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });

#ifdef _WIN32
        // The narrow path would be read in the ANSI code page, so a non-ASCII folder name would fail
        gzFile file = gzopen_w(archive.c_str(), "wb9");
#else
        gzFile file = gzopen(archive.string().c_str(), "wb9");
#endif

        if (file == nullptr)
            return "cannot write " + archive.string();

        auto fail = [&](const std::string& what) {
            gzclose(file);
            fs::remove(archive, error);
            return what;
        };

        std::vector<char> block;

        for (const auto& entry : entries)
        {
            if (const auto refusal = header(entry, block); not refusal.empty())
                return fail(refusal);

            if (not write(file, block.data(), 512))
                return fail("cannot write " + archive.string());

            if (entry.directory)
                continue;

            std::ifstream in(entry.source, std::ios::binary);
            std::vector<char> chunk(1 << 16);
            std::uintmax_t left = entry.size;

            while (left > 0)
            {
                in.read(chunk.data(), static_cast<std::streamsize>(std::min<std::uintmax_t>(left, chunk.size())));
                const auto got = static_cast<std::size_t>(in.gcount());

                if (got == 0)
                    return fail("cannot read " + entry.source.string());

                if (not write(file, chunk.data(), got))
                    return fail("cannot write " + archive.string());

                left -= got;
            }

            const std::size_t padding = (512 - entry.size % 512) % 512;
            const std::vector<char> zeros(padding, '\0');

            if (not write(file, zeros.data(), padding))
                return fail("cannot write " + archive.string());
        }

        // The end of an archive is two blocks of zeros
        const std::vector<char> end(1024, '\0');

        if (not write(file, end.data(), end.size()))
            return fail("cannot write " + archive.string());

        if (gzclose(file) != Z_OK)
            return "cannot write " + archive.string();

        return "";
    }
}
