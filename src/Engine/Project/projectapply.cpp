#include "stdafx.h"

#include "projectapply.h"

#include <filesystem>

#include "ECS/entitysystem.h"
#include "ECS/system.h"
#include "Renderer/renderer.h"
#include "Scene/scenemanager.h"
#include "Systems/windowrequests.h"
#include "UI/ttftext.h"

namespace pg
{
    namespace
    {
        bool fileExists(const std::string& path)
        {
            std::error_code error;

            return std::filesystem::is_regular_file(path, error);
        }

        // One script system owning every data component, as createSystem(...).ownComponent(name, defaults...).noSave().build() makes it
        void declareComponents(EntitySystem& ecs, const ProjectFile& project)
        {
            if (project.components.empty())
                return;

            std::vector<std::string> names;
            std::unordered_map<std::string, ElementMap> defaults;

            for (const auto& component : project.components)
            {
                names.push_back(component.name);
                defaults[component.name] = component.fields;
            }

            auto* system = new StandardSystemImpl(
                "Project components",
                names,
                defaults,
                false,      // the program's own systems save; these components are saved with their entities
                nullptr, "",
                {}, {}, {},
                nullptr, "",
                nullptr, nullptr, nullptr,
                nullptr, "");

            ecs.registerSystem(system);
        }
    }

    bool applyProjectSetup(EntitySystem& ecs, MasterRenderer& renderer, WindowRequests& window, const ProjectFile& project, std::vector<std::string>& errors)
    {
        const auto before = errors.size();

        window.setTitle(project.title.empty() ? project.name : project.title);
        window.setClearColor(static_cast<float>(project.clear[0]), static_cast<float>(project.clear[1]), static_cast<float>(project.clear[2]));

        declareComponents(ecs, project);

        for (size_t i = 0; i < project.assets.size(); ++i)
        {
            const auto& asset = project.assets[i];
            const std::string at = "assets[" + std::to_string(i) + "] \"" + asset.name + "\": ";

            if (not fileExists(asset.path))
            {
                errors.push_back(at + "no file " + asset.path);
                continue;
            }

            switch (parseAssetKind(asset.kind).value_or(AssetKind::Texture))
            {
                case AssetKind::Texture:
                    renderer.queueRegisterTexture(asset.name, asset.path.c_str());
                    break;

                case AssetKind::Atlas:
                    if (not fileExists(asset.atlas))
                        errors.push_back(at + "no file " + asset.atlas);
                    else
                        renderer.queueRegisterAtlasTexture(asset.name, asset.path.c_str(), asset.atlas.c_str());
                    break;

                case AssetKind::Font:
                    if (auto ttf = ecs.getSystem<TTFTextSystem>())
                        ttf->registerFont(asset.path, asset.name, asset.size);
                    else
                        errors.push_back(at + "no text system to load a font with");
                    break;
            }
        }

        return errors.size() == before;
    }

    void applyProjectStart(EntitySystem& ecs, const ProjectFile& project)
    {
        if (not project.scene.empty())
            ecs.sendEvent(LoadScene{"scenes/" + project.scene + ".sz"});
    }
}
