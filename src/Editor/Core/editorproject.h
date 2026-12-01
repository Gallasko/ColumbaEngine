#pragma once

#include <string>
#include <vector>

#include "Project/projectfile.h"

namespace pg
{
    namespace editor
    {
        /** @brief An open project: its folder and its project.sz */
        struct EditorProject
        {
            std::string folder;
            ProjectFile file;

            /** @brief A path of the project (relative, as project.sz holds them) joined onto its folder */
            std::string path(const std::string& relative) const;

            /** @brief Writes project.sz from `file` */
            bool save(std::string& error) const;
        };

        /**
         * @brief A new project in `folder`, from the Empty template
         *
         * project.sz (the name, 1280x720, scene "main"), an empty scenes/main.sz, empty assets/ and systems/; no main.pg.
         * Refuses a folder that is not empty.
         */
        bool createProject(const std::string& folder, const std::string& name, EditorProject& out, std::string& error);

        /** @brief The project in `folder`; every problem of its project.sz goes into `errors` */
        bool openProject(const std::string& folder, EditorProject& out, std::vector<std::string>& errors);

        /** @brief The editor's own settings, kept between runs */
        struct Preferences
        {
            /** @brief Project folders, newest first, at most 10, existing ones only */
            std::vector<std::string> recent;

            float gridStep = 16.0f;
            bool gridSnap = true;

            inline static std::string getType() { return "EditorPreferences"; }
        };

        /** @brief `folder` on top of the recent projects, once; folders gone are dropped; ten kept */
        void addRecent(Preferences& preferences, const std::string& folder);

        /** @brief The defaults when the file is missing or holds no preferences */
        Preferences loadPreferences(const std::string& path);

        void savePreferences(const std::string& path, const Preferences& preferences);

        /** @brief $XDG_CONFIG_HOME, or ~/.config, + /columba/editor.sz */
        std::string preferencesPath();
    }

    template <>
    void serialize(Archive& archive, const editor::Preferences& value);

    template <>
    editor::Preferences deserialize(const UnserializedObject& serialized);
}
