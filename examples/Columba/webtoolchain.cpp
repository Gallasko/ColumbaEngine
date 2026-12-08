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
        const auto path = (std::filesystem::path(tree) / "export" / "columba_web_toolchain.sz").string();

        std::error_code fsError;

        if (not std::filesystem::is_regular_file(path, fsError))
        {
            error = "no web toolchain record " + path + ": run make ColumbaWebRunner in " + tree;
            return false;
        }

        // Read only: a serializer that saves would write the file back
        Serializer serializer(false);
        serializer.setFile(path);

        if (serializer.getSerializedMap().count("toolchain") == 0)
        {
            error = path + " holds no toolchain: run make ColumbaWebRunner in " + tree;
            return false;
        }

        out = serializer.deserializeObject<WebToolchain>("toolchain");

        if (out.compiler.empty() or out.linkInputs.empty())
        {
            error = path + " is incomplete: run make ColumbaWebRunner in " + tree;
            return false;
        }

        return true;
    }
}
