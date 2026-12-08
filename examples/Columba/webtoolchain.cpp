#include "stdafx.h"

#include "webtoolchain.h"

#include <filesystem>
#include <system_error>

#include "serialization.h"

namespace pg
{
    template <>
    WebToolchain deserialize(const UnserializedObject& serialized)
    {
        WebToolchain data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "tree", data.tree);
        defaultDeserialize(serialized, "compiler", data.compiler);
        defaultDeserialize(serialized, "compileFlags", data.compileFlags);
        defaultDeserialize(serialized, "linkInputs", data.linkInputs);
        defaultDeserialize(serialized, "linkFlags", data.linkFlags);
        defaultDeserialize(serialized, "engineFiles", data.engineFiles);
        defaultDeserialize(serialized, "threads", data.threads);

        return data;
    }

    bool readWebToolchain(const std::string& tree, WebToolchain& out, std::string& error)
    {
        return readToolchainRecord(tree, "columba_web_toolchain.sz", out, error);
    }

    bool readToolchainRecord(const std::string& tree, const std::string& file, WebToolchain& out, std::string& error)
    {
        const auto path = (std::filesystem::path(tree) / "export" / file).string();

        // The target that writes it: the web runner's or the desktop runner's
        const bool desktop = file.find("desktop") != std::string::npos;
        const std::string build = std::string("run make ") + (desktop ? "ColumbaDesktopRunner" : "ColumbaWebRunner") + " in " + tree;

        std::error_code fsError;

        if (not std::filesystem::is_regular_file(path, fsError))
        {
            error = std::string("no ") + (desktop ? "desktop" : "web") + " toolchain record " + path + ": " + build;

            // cmake writes the desktop record, and only when the export can link: its warning says what is missing
            if (desktop)
                error += " (no record after it: run cmake . in " + tree + " and read its warning; the export needs the static libpng16.a and "
                         "libz.a, apt install libpng-dev zlib1g-dev, and a freetype without bzip2, brotli or harfbuzz)";

            return false;
        }

        // Read only: a serializer that saves would write the file back
        Serializer serializer(false);
        serializer.setFile(path);

        if (serializer.getSerializedMap().count("toolchain") == 0)
        {
            error = path + " holds no toolchain: " + build;
            return false;
        }

        out = serializer.deserializeObject<WebToolchain>("toolchain");

        if (out.compiler.empty() or out.linkInputs.empty())
        {
            error = path + " is incomplete: " + build;
            return false;
        }

        return true;
    }
}
