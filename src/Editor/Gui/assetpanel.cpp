#include "stdafx.h"

#include "Gui/assetpanel.h"

#include <sstream>

#include "logger.h"
#include "Helpers/tinyfiledialogs.h"
#include "Renderer/renderer.h"
#include "Scene/scenemanager.h"
#include "2D/texture.h"
#include "UI/themesystem.h"
#include "UI/ttftext.h"

#include "Core/assetimport.h"
#include "Gui/editortheme.h"
#include "Gui/sceneview.h"
#include "Gui/startscreen.h"

namespace pg
{
    namespace editor
    {
        namespace
        {
            constexpr const char* DOM = "Editor assets";

            // The strip the tiles sit in: the bottom of the area the panels leave (left list 200 px wide)
            constexpr float stripX = 210.0f;
            constexpr float stripBottomMargin = 70.0f;
            constexpr float tileSize = 48.0f;
            constexpr float tileSpacing = 64.0f;
        }

        void AssetPanel::execute()
        {
            if (not refillRequested)
                return;

            refillRequested = false;

            loadNew();
            refill();
        }

        void AssetPanel::onEvent(const ImportAssetsDialog&)
        {
            auto projects = ecsRef->getSystem<ProjectSystem>();
            auto core = ecsRef->getSystem<EditorCore>();

            if (not projects or not projects->project or not core)
                return;

            const char* filters[3] = {"*.png", "*.ttf", "*.otf"};
            const char* chosen = tinyfd_openFileDialog("Import assets", nullptr, 3, filters, "Images and fonts", 1);

            if (not chosen)
                return;

            // Several files come separated by '|'
            std::stringstream files(chosen);
            std::string file;

            while (std::getline(files, file, '|'))
            {
                std::string name, error;
                auto command = importAsset(*projects->project, file, name, error);

                if (not command)
                {
                    LOG_ERROR(DOM, error);
                    continue;
                }

                core->run(std::move(command));
                LOG_INFO(DOM, "Imported " << file << " as " << name);
            }
        }

        void AssetPanel::onEvent(const OnMouseClick& event)
        {
            if (event.button != SDL_BUTTON_LEFT)
                return;

            draggedAsset.clear();

            for (const auto& [name, tile] : tiles)
            {
                auto picture = ecsRef->getComponent<PositionComponent>(tile.picture.id);

                if (picture and picture->visible and inClipBound(tile.picture, event.pos.x, event.pos.y))
                {
                    draggedAsset = name;
                    return;
                }
            }
        }

        void AssetPanel::onEvent(const OnMouseRelease& event)
        {
            if (draggedAsset.empty())
                return;

            const auto asset = draggedAsset;
            draggedAsset.clear();

            // Dropped back on the strip: nothing placed
            auto camera = ecsRef->getSystem<SceneCameraSystem>();
            const float stripTop = camera ? camera->windowHeight() - stripBottomMargin - 10.0f : 0.0f;

            if (event.pos.y >= stripTop)
                return;

            placeSprite(asset, event.pos.x, event.pos.y);
        }

        void AssetPanel::loadNew()
        {
            auto projects = ecsRef->getSystem<ProjectSystem>();

            if (not projects or not projects->project)
                return;

            const auto& project = *projects->project;

            for (const auto& asset : project.file.assets)
            {
                if (loaded.count(asset.name))
                    continue;

                loaded.insert(asset.name);

                // Loaded by the project's opening already
                if (projects->loadedAtOpen.count(asset.name))
                    continue;

                const auto path = project.path(asset.path);

                switch (parseAssetKind(asset.kind).value_or(AssetKind::Texture))
                {
                    case AssetKind::Texture:
                        renderer->queueRegisterTexture(asset.name, path.c_str());
                        break;

                    case AssetKind::Atlas:
                        renderer->queueRegisterAtlasTexture(asset.name, path.c_str(), project.path(asset.atlas).c_str());
                        break;

                    case AssetKind::Font:
                        if (auto ttf = ecsRef->getSystem<TTFTextSystem>())
                            ttf->registerFont(path, asset.name, asset.size);
                        break;
                }
            }
        }

        void AssetPanel::refill()
        {
            auto projects = ecsRef->getSystem<ProjectSystem>();
            auto camera = ecsRef->getSystem<SceneCameraSystem>();
            auto theme = ecsRef->getSystem<ThemeSystem>();

            std::set<std::string> present;

            if (projects and projects->project)
            {
                const float y = (camera ? camera->windowHeight() : 640.0f) - stripBottomMargin;
                float x = stripX;

                for (const auto& asset : projects->project->file.assets)
                {
                    present.insert(asset.name);

                    auto it = tiles.find(asset.name);

                    if (it == tiles.end())
                    {
                        Tile tile;
                        const bool font = parseAssetKind(asset.kind) == AssetKind::Font;

                        if (font)
                            tile.picture = makeEditorText(ecsRef, theme, 0.0f, 0.0f, 20.0f, asset.name, "Aa", 0.6f).entity;
                        else
                            tile.picture = makeUiTexture(ecsRef, tileSize, tileSize, asset.name).entity;

                        tile.label = makeEditorText(ecsRef, theme, 0.0f, 0.0f, 20.0f, "light", asset.name, 0.3f).entity;

                        it = tiles.emplace(asset.name, tile).first;

                        // It exists from the next pass: placed then
                        refillRequested = true;
                    }

                    // Placed and shown in place: the strip is refilled, not rebuilt
                    if (auto picture = ecsRef->getComponent<PositionComponent>(it->second.picture.id))
                    {
                        picture->setX(x);
                        picture->setY(y);
                        picture->setZ(20.0f);
                        picture->setVisibility(true);
                    }

                    if (auto label = ecsRef->getComponent<PositionComponent>(it->second.label.id))
                    {
                        label->setX(x);
                        label->setY(y + tileSize + 2.0f);
                        label->setZ(20.0f);
                        label->setVisibility(true);
                    }

                    x += tileSpacing;
                }
            }

            // An asset gone (an import undone): its tile hides
            for (auto& [name, tile] : tiles)
            {
                if (present.count(name))
                    continue;

                if (auto picture = ecsRef->getComponent<PositionComponent>(tile.picture.id))
                    picture->setVisibility(false);

                if (auto label = ecsRef->getComponent<PositionComponent>(tile.label.id))
                    label->setVisibility(false);
            }
        }

        void AssetPanel::placeSprite(const std::string& name, float screenX, float screenY)
        {
            auto projects = ecsRef->getSystem<ProjectSystem>();

            if (not projects or not projects->project)
                return;

            const ProjectAsset* asset = nullptr;

            for (const auto& item : projects->project->file.assets)
            {
                if (item.name == name)
                    asset = &item;
            }

            if (not asset or parseAssetKind(asset->kind) == AssetKind::Font)
                return;

            int width = 64, height = 64;
            readImageSize(projects->project->path(asset->path), width, height);

            auto world = sceneWorld(ecsRef, screenX, screenY);

            if (auto camera = ecsRef->getSystem<SceneCameraSystem>())
            {
                world.x = camera->snapValue(world.x, nullptr);
                world.y = camera->snapValue(world.y, nullptr);
            }

            auto sprite = makeUiTexture(ecsRef, static_cast<float>(width), static_cast<float>(height), name);
            sprite.get<PositionComponent>()->setX(world.x);
            sprite.get<PositionComponent>()->setY(world.y);

            ecsRef->attach<SceneElement>(sprite.entity);
            ecsRef->attach<EntityName>(sprite.entity, name + " " + std::to_string(sprite.entity.id));

            ecsRef->sendEvent(EditorEntityCreated{sprite.entity.id, "Place " + name});
            ecsRef->sendEvent(InspectEvent{sprite.entity.id});
        }
    }
}
