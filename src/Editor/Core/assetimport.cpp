#include "stdafx.h"

#include "Core/assetimport.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <vector>

#include "Core/commands.h"

namespace pg
{
    namespace editor
    {
        namespace
        {
            namespace fs = std::filesystem;

            std::string lower(std::string text)
            {
                std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return text;
            }

            bool isInside(const fs::path& file, const fs::path& folder)
            {
                std::error_code error;
                const auto canonicalFile = fs::weakly_canonical(file, error);
                const auto canonicalFolder = fs::weakly_canonical(folder, error);

                auto relative = canonicalFile.lexically_relative(canonicalFolder);

                return not relative.empty() and relative.native()[0] != '.';
            }

            // The entry added to the project, the copies made, project.sz rewritten: done and undone as one
            struct ImportAssetCommand : public Command
            {
                ImportAssetCommand(EditorProject& project, ProjectAsset asset, std::vector<std::pair<std::string, std::string>> copies) :
                    project(project), asset(std::move(asset)), copies(std::move(copies)) {}

                void execute(EntitySystem& ecs) override
                {
                    steps.clear();

                    for (const auto& [from, to] : copies)
                        steps.push_back(copyFile(from, to));

                    project.file.assets.push_back(asset);
                    steps.push_back(writeFile(project.path(projectFileName), projectFileText(project.file)));

                    for (auto& step : steps)
                        step->execute(ecs);
                }

                void undo(EntitySystem& ecs) override
                {
                    for (auto it = steps.rbegin(); it != steps.rend(); ++it)
                        (*it)->undo(ecs);

                    auto& assets = project.file.assets;
                    assets.erase(std::remove_if(assets.begin(), assets.end(), [this](const ProjectAsset& item) { return item.name == asset.name; }), assets.end());
                }

                std::string label() const override { return "Import " + fs::path(asset.path).filename().string(); }

                EditorProject& project;
                ProjectAsset asset;
                std::vector<std::pair<std::string, std::string>> copies;
                std::vector<std::unique_ptr<Command>> steps;
            };
        }

        std::optional<AssetKind> kindOf(const std::string& file)
        {
            const fs::path path(file);
            const auto extension = lower(path.extension().string());

            if (extension == ".ttf" or extension == ".otf")
                return AssetKind::Font;

            if (extension == ".png")
            {
                auto description = path;
                description.replace_extension(".json");

                std::error_code error;
                return fs::is_regular_file(description, error) ? AssetKind::Atlas : AssetKind::Texture;
            }

            return std::nullopt;
        }

        std::unique_ptr<Command> importAsset(EditorProject& project, const std::string& file, std::string& name, std::string& error)
        {
            const fs::path source(file);
            const auto kind = kindOf(file);

            if (not kind)
            {
                error = "cannot import " + source.filename().string() + ": not a .png, .ttf or .otf";
                return nullptr;
            }

            std::error_code fsError;

            if (not fs::is_regular_file(source, fsError))
            {
                error = "cannot import " + file + ": no such file";
                return nullptr;
            }

            const fs::path assets = project.path("assets");
            const bool inside = isInside(source, assets);

            // A name no asset has, and (when copied) a file name no file in assets/ has
            const auto stem = source.stem().string();
            const auto extension = source.extension().string();

            auto taken = [&](const std::string& candidate) {
                for (const auto& asset : project.file.assets)
                {
                    if (asset.name == candidate)
                        return true;
                }

                return not inside and fs::exists(assets / (candidate + extension), fsError);
            };

            name = stem;

            for (int i = 2; taken(name); ++i)
                name = stem + "_" + std::to_string(i);

            ProjectAsset asset;
            asset.name = name;
            asset.kind = assetKindName(*kind);

            std::vector<std::pair<std::string, std::string>> copies;

            if (inside)
                asset.path = fs::weakly_canonical(source, fsError).lexically_relative(fs::weakly_canonical(project.folder, fsError)).generic_string();
            else
            {
                asset.path = "assets/" + name + extension;
                copies.emplace_back(source.string(), project.path(asset.path));
            }

            if (*kind == AssetKind::Atlas)
            {
                auto description = source;
                description.replace_extension(".json");

                if (inside)
                    asset.atlas = fs::weakly_canonical(description, fsError).lexically_relative(fs::weakly_canonical(project.folder, fsError)).generic_string();
                else
                {
                    asset.atlas = "assets/" + name + ".json";
                    copies.emplace_back(description.string(), project.path(asset.atlas));
                }
            }

            return std::make_unique<ImportAssetCommand>(project, asset, copies);
        }
    }
}
