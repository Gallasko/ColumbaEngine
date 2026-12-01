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

    /** @brief One asset a project loads at start, under its name */
    struct ProjectAsset
    {
        std::string name;
        std::string path;
        /** @brief The atlas description, for the atlas kind only */
        std::string atlas;
        /** @brief As read: checkProjectFile tells a kind it does not know (parseAssetKind gives the kind) */
        std::string kind = "texture";
        /** @brief The glyphs' pixel size, for the font kind only */
        int size = 48;
    };

    /** @brief A data component the project declares, with the defaults of its fields (int, double, string or bool) */
    struct ProjectComponent
    {
        std::string name;
        ElementMap fields;
    };

    /**
     * @brief project.sz: what a project is made of, written by the editor and read by the runner
     *
     * Every path is relative to the project folder.
     */
    struct ProjectFile
    {
        std::string name;
        int width = 1280;
        int height = 720;
        /** @brief Empty: the name */
        std::string title;
        std::array<int, 3> clear{0, 0, 0};
        /** @brief A file in scenes/ without its .sz; empty: no scene */
        std::string scene;
        std::vector<ProjectAsset> assets;
        std::vector<ProjectComponent> components;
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
