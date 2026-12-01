#include "stdafx.h"

#include "projectfile.h"

#include <filesystem>
#include <fstream>
#include <unordered_set>

namespace pg
{
    namespace
    {
        // The object's name in project.sz
        constexpr const char* projectObjectName = "project";
    }

    std::optional<AssetKind> parseAssetKind(const std::string& kind)
    {
        if (kind == "texture")
            return AssetKind::Texture;

        if (kind == "atlas")
            return AssetKind::Atlas;

        if (kind == "font")
            return AssetKind::Font;

        return std::nullopt;
    }

    const char* assetKindName(AssetKind kind)
    {
        switch (kind)
        {
            case AssetKind::Atlas: return "atlas";
            case AssetKind::Font: return "font";
            case AssetKind::Texture: break;
        }

        return "texture";
    }

    template <>
    void serialize(Archive& archive, const ProjectAsset& value)
    {
        archive.startSerialization("ProjectAsset");

        serialize(archive, "name", value.name);
        serialize(archive, "path", value.path);
        serialize(archive, "kind", value.kind);

        if (not value.atlas.empty())
            serialize(archive, "atlas", value.atlas);

        if (parseAssetKind(value.kind) == AssetKind::Font)
            serialize(archive, "size", value.size);

        archive.endSerialization();
    }

    template <>
    ProjectAsset deserialize(const UnserializedObject& serialized)
    {
        ProjectAsset data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "name", data.name);
        defaultDeserialize(serialized, "path", data.path);
        defaultDeserialize(serialized, "kind", data.kind);
        defaultDeserialize(serialized, "atlas", data.atlas);
        defaultDeserialize(serialized, "size", data.size);

        return data;
    }

    template <>
    void serialize(Archive& archive, const ProjectComponent& value)
    {
        archive.startSerialization("ProjectComponent");

        serialize(archive, "name", value.name);
        serialize(archive, "fields", value.fields);

        archive.endSerialization();
    }

    template <>
    ProjectComponent deserialize(const UnserializedObject& serialized)
    {
        ProjectComponent data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "name", data.name);
        defaultDeserialize(serialized, "fields", data.fields);

        return data;
    }

    template <>
    void serialize(Archive& archive, const ProjectFile& value)
    {
        archive.startSerialization(ProjectFile::getType());

        serialize(archive, "name", value.name);
        serialize(archive, "width", value.width);
        serialize(archive, "height", value.height);
        serialize(archive, "title", value.title);
        serialize(archive, "clearR", value.clear[0]);
        serialize(archive, "clearG", value.clear[1]);
        serialize(archive, "clearB", value.clear[2]);
        serialize(archive, "scene", value.scene);
        serialize(archive, "assets", value.assets);
        serialize(archive, "components", value.components);
        serialize(archive, "scripts", value.scripts);

        archive.endSerialization();
    }

    template <>
    ProjectFile deserialize(const UnserializedObject& serialized)
    {
        ProjectFile data;

        if (serialized.isNull())
            return data;

        defaultDeserialize(serialized, "name", data.name);
        defaultDeserialize(serialized, "width", data.width);
        defaultDeserialize(serialized, "height", data.height);
        defaultDeserialize(serialized, "title", data.title);
        defaultDeserialize(serialized, "clearR", data.clear[0]);
        defaultDeserialize(serialized, "clearG", data.clear[1]);
        defaultDeserialize(serialized, "clearB", data.clear[2]);
        defaultDeserialize(serialized, "scene", data.scene);
        defaultDeserialize(serialized, "assets", data.assets);
        defaultDeserialize(serialized, "components", data.components);
        defaultDeserialize(serialized, "scripts", data.scripts);

        return data;
    }

    bool readProjectFile(const std::string& path, ProjectFile& out, std::vector<std::string>& errors)
    {
        std::error_code fsError;

        if (not std::filesystem::is_regular_file(path, fsError))
        {
            errors.push_back(std::string(projectFileName) + ": no file " + path);
            return false;
        }

        // Read only: a serializer that saves would write the file back
        Serializer serializer(false);
        serializer.setFile(path);

        if (serializer.getSerializedMap().count(projectObjectName) == 0)
        {
            errors.push_back(std::string(projectFileName) + ": no project in this file (" + path + ")");
            return false;
        }

        out = serializer.deserializeObject<ProjectFile>(projectObjectName);

        return checkProjectFile(out, errors);
    }

    bool checkProjectFile(const ProjectFile& project, std::vector<std::string>& errors)
    {
        const auto before = errors.size();

        if (project.width <= 0)
            errors.push_back("width: must be positive");

        if (project.height <= 0)
            errors.push_back("height: must be positive");

        std::unordered_set<std::string> names;

        for (size_t i = 0; i < project.assets.size(); ++i)
        {
            const auto& asset = project.assets[i];
            const std::string at = "assets[" + std::to_string(i) + "]";

            if (asset.name.empty())
                errors.push_back(at + ".name: missing");
            else if (not names.insert(asset.name).second)
                errors.push_back(at + ".name: \"" + asset.name + "\" is used twice");

            if (asset.path.empty())
                errors.push_back(at + ".path: missing");

            const auto kind = parseAssetKind(asset.kind);

            if (not kind)
                errors.push_back(at + ".kind: must be \"texture\", \"atlas\" or \"font\"");
            else if (*kind == AssetKind::Atlas and asset.atlas.empty())
                errors.push_back(at + ".atlas: missing");
            else if (*kind == AssetKind::Font and asset.size <= 0)
                errors.push_back(at + ".size: must be positive");
        }

        std::unordered_set<std::string> componentNames;

        for (size_t i = 0; i < project.components.size(); ++i)
        {
            const auto& component = project.components[i];
            const std::string at = "components[" + std::to_string(i) + "]";

            if (component.name.empty())
                errors.push_back(at + ".name: missing");
            else if (not componentNames.insert(component.name).second)
                errors.push_back(at + ".name: \"" + component.name + "\" is used twice");
        }

        for (size_t i = 0; i < project.scripts.size(); ++i)
        {
            if (project.scripts[i].empty())
                errors.push_back("scripts[" + std::to_string(i) + "]: empty");
        }

        return errors.size() == before;
    }

    std::string projectFileText(const ProjectFile& project)
    {
        Archive archive;
        serialize(archive, project);

        // As Serializer::registerToFile writes one object
        std::ostringstream text;
        text << ARCHIVEVERSION << std::endl << projectObjectName << ": " << archive.container.str() << std::endl;

        return text.str();
    }

    bool saveProjectFile(const std::string& path, const ProjectFile& project, std::string& error)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);

        if (not file)
        {
            error = std::string(projectFileName) + ": cannot write " + path;
            return false;
        }

        file << projectFileText(project);

        if (not file)
        {
            error = std::string(projectFileName) + ": cannot write " + path;
            return false;
        }

        return true;
    }
}
