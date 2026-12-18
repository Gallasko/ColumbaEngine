#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "serialization.h"
#include "Memory/elementtype.h"

namespace pg
{
    enum class AssetKind { Texture, Atlas, Font };

    /** @brief "texture", "atlas" or "font"; none for anything else */
    std::optional<AssetKind> parseAssetKind(const std::string& kind);

    const char* assetKindName(AssetKind kind);

    /** @brief An asset the project loads at startup and registers under its name */
    struct ProjectAsset
    {
        /** @brief The name by which the program refers to the texture, atlas or font */
        std::string name;
        /** @brief The path of the asset file, relative to the project folder */
        std::string path;
        /** @brief The atlas description file; used only by the atlas kind */
        std::string atlas;
        // Kept as read: checkProjectFile names a kind it does not know (parseAssetKind gives the kind)
        /** @brief The kind of asset: texture, atlas or font */
        std::string kind = "texture";
        /** @brief The pixel size of the glyphs; used only by the font kind */
        int size = 48;
    };

    /** @brief A data component declared by the project, with default values for its fields (int, double, string or bool) */
    struct ProjectComponent
    {
        /** @brief The component's name, under which entities hold it */
        std::string name;
        /** @brief The default value of each field, keyed by the field's name */
        ElementMap fields;
    };

    /**
     * @brief project.sz describes a project; the editor writes it and the runner reads it
     *
     * Every path is relative to the project folder.
     */
    struct ProjectFile
    {
        /** @brief The project's name, also used as the window title when `title` is empty */
        std::string name;
        /** @brief The window width in pixels; ignored when columba is given --width or --height */
        int width = 1280;
        /** @brief The window height in pixels; ignored when columba is given --width or --height */
        int height = 720;
        /** @brief The window title; when it is empty, the project's name is used */
        std::string title;
        /** @brief The background colour drawn behind everything, as red, green and blue values from 0 to 255 (clearR, clearG and clearB in the file) */
        std::array<int, 3> clear{0, 0, 0};
        /** @brief The name of a file in scenes/, without its .sz extension, loaded after the scripts have run; when empty, no scene is loaded */
        std::string scene;
        /** @brief Assets loaded before the program runs: textures and atlases are registered with the renderer, fonts with the text system */
        std::vector<ProjectAsset> assets;
        /** @brief Data components with the default values of their fields, all owned by a single script system named "Project components" */
        std::vector<ProjectComponent> components;
        /** @brief Scripts run in order after main.pg; the first one that fails ends the program */
        std::vector<std::string> scripts;

        inline static std::string getType() { return "ProjectFile"; }
    };

    constexpr const char* projectFileName = "project.sz";

    template <>
    void serialize(Archive& archive, const ProjectAsset& value);

    template <>
    ProjectAsset deserialize(const UnserializedObject& serialized);

    template <>
    void serialize(Archive& archive, const ProjectComponent& value);

    template <>
    ProjectComponent deserialize(const UnserializedObject& serialized);

    template <>
    void serialize(Archive& archive, const ProjectFile& value);

    template <>
    ProjectFile deserialize(const UnserializedObject& serialized);

    /** @brief Read `path` and check it; every problem goes into `errors` */
    bool readProjectFile(const std::string& path, ProjectFile& out, std::vector<std::string>& errors);

    /** @brief Every problem of `project`, each named by its field path (`assets[1].kind: ...`); false if any */
    bool checkProjectFile(const ProjectFile& project, std::vector<std::string>& errors);

    /** @brief The text saveProjectFile writes (for an edit that writes the file and can be undone) */
    std::string projectFileText(const ProjectFile& project);

    bool saveProjectFile(const std::string& path, const ProjectFile& project, std::string& error);
}
