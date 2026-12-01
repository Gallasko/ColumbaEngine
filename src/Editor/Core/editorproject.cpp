#include "stdafx.h"

#include "Core/editorproject.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "Scene/scenemanager.h"

namespace pg
{
    template <>
    void serialize(Archive& archive, const editor::Preferences& value)
    {
        archive.startSerialization(editor::Preferences::getType());

        serialize(archive, "recent", value.recent);
        serialize(archive, "gridStep", value.gridStep);
        serialize(archive, "gridSnap", value.gridSnap);

        archive.endSerialization();
    }

    template <>
    editor::Preferences deserialize(const UnserializedObject& serialized)
    {
        editor::Preferences data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "recent", data.recent);
        defaultDeserialize(serialized, "gridStep", data.gridStep);
        defaultDeserialize(serialized, "gridSnap", data.gridSnap);

        return data;
    }

    namespace editor
    {
        namespace
        {
            namespace fs = std::filesystem;

            constexpr const char* preferencesObjectName = "preferences";

            bool isDirectory(const std::string& folder)
            {
                std::error_code error;

                return fs::is_directory(folder, error);
            }

            // One object in the engine's format, as Serializer::registerToFile writes it
            template <typename Type>
            bool writeObject(const std::string& path, const std::string& name, const Type& value)
            {
                Archive archive;
                serialize(archive, value);

                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file << ARCHIVEVERSION << std::endl << name << ": " << archive.container.str() << std::endl;

                return static_cast<bool>(file);
            }
        }

        std::string EditorProject::path(const std::string& relative) const
        {
            return (fs::path(folder) / relative).lexically_normal().string();
        }

        bool EditorProject::save(std::string& error) const
        {
            return saveProjectFile(path(projectFileName), file, error);
        }

        bool createProject(const std::string& folder, const std::string& name, EditorProject& out, std::string& error)
        {
            std::error_code fsError;

            if (fs::exists(folder, fsError) and not fs::is_empty(folder, fsError))
            {
                error = folder + " is not empty: a new project needs an empty folder";
                return false;
            }

            fs::create_directories(fs::path(folder) / "scenes", fsError);
            fs::create_directories(fs::path(folder) / "assets", fsError);
            fs::create_directories(fs::path(folder) / "systems", fsError);

            if (fsError)
            {
                error = "cannot make the folders of " + folder + ": " + fsError.message();
                return false;
            }

            EditorProject project;
            project.folder = fs::absolute(folder, fsError).lexically_normal().string();
            project.file.name = name;
            project.file.scene = "main";

            // An empty scene, as the scene system writes one
            if (not writeObject(project.path("scenes/main.sz"), "scenedata", SceneFile{}))
            {
                error = "cannot write " + project.path("scenes/main.sz");
                return false;
            }

            if (not project.save(error))
                return false;

            out = project;

            return true;
        }

        bool openProject(const std::string& folder, EditorProject& out, std::vector<std::string>& errors)
        {
            std::error_code fsError;
            const auto absolute = fs::absolute(folder, fsError).lexically_normal().string();

            if (not fs::is_regular_file(fs::path(absolute) / projectFileName, fsError))
            {
                errors.push_back(absolute + " has no " + projectFileName + ": not a project folder");
                return false;
            }

            EditorProject project;
            project.folder = absolute;

            if (not readProjectFile(project.path(projectFileName), project.file, errors))
                return false;

            out = project;

            return true;
        }

        void addRecent(Preferences& preferences, const std::string& folder)
        {
            auto& recent = preferences.recent;

            recent.erase(std::remove_if(recent.begin(), recent.end(), [&folder](const std::string& item) {
                return item == folder or not isDirectory(item);
            }), recent.end());

            recent.insert(recent.begin(), folder);

            if (recent.size() > 10)
                recent.resize(10);
        }

        Preferences loadPreferences(const std::string& path)
        {
            std::error_code error;

            if (not fs::is_regular_file(path, error))
                return Preferences{};

            Serializer serializer(false);
            serializer.setFile(path);

            if (serializer.getSerializedMap().count(preferencesObjectName) == 0)
                return Preferences{};

            return serializer.deserializeObject<Preferences>(preferencesObjectName);
        }

        void savePreferences(const std::string& path, const Preferences& preferences)
        {
            std::error_code error;
            fs::create_directories(fs::path(path).parent_path(), error);

            writeObject(path, preferencesObjectName, preferences);
        }

        std::string preferencesPath()
        {
            fs::path base;

            if (const char* config = std::getenv("XDG_CONFIG_HOME"); config and *config)
                base = config;
            else if (const char* home = std::getenv("HOME"); home and *home)
                base = fs::path(home) / ".config";
            else
                base = ".";

            return (base / "columba" / "editor.sz").string();
        }
    }
}
