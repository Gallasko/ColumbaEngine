#pragma once

#include <memory>
#include <optional>
#include <string>

#include "Core/editorproject.h"
#include "Core/history.h"

namespace pg
{
    namespace editor
    {
        /** @brief .png: a texture, or an atlas when a .json of the same stem sits beside it; .ttf and .otf: a font */
        std::optional<AssetKind> kindOf(const std::string& file);

        /**
         * @brief The import of `file` into the project, as one undoable command
         *
         * It copies the file into assets/ (an atlas brings its .json), adds the entry to `project` (kept up to
         * date in memory) and writes project.sz. The name is the file's stem, made unique with _2, _3...; a file
         * already inside assets/ is not copied. `name` receives the name; nullptr and `error` when the file
         * cannot be imported. `project` must outlive the command (the editor's open project does).
         */
        std::unique_ptr<Command> importAsset(EditorProject& project, const std::string& file, std::string& name, std::string& error);
    }
}
