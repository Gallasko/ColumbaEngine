#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "ECS/system.h"
#include "Input/inputcomponent.h"

#include "Core/editorcore.h"

namespace pg
{
    class MasterRenderer;

    namespace editor
    {
        /** @brief File > Import...: ask for files and import them into the open project */
        struct ImportAssetsDialog {};

        /** @brief A project was opened: what shows its content refills */
        struct ProjectOpened {};

        /**
         * @brief The project's assets along the bottom of the scene view
         *
         * A tile per asset (a preview for textures, the name for fonts), refilled in place when the assets change.
         * Each new asset is loaded into the editor at once. A texture tile dragged onto the scene view places a
         * sprite there, at the image's own size.
         */
        struct AssetPanel : public System<
            Listener<ImportAssetsDialog>, Listener<ProjectOpened>, Listener<EditorHistoryChanged>,
            Listener<OnMouseClick>, Listener<OnMouseRelease>, InitSys>
        {
            explicit AssetPanel(MasterRenderer* renderer) : renderer(renderer) {}

            std::string getSystemName() const override { return "Editor Assets"; }

            void init() override {}

            void execute() override;

            void onEvent(const ImportAssetsDialog& event) override;
            void onEvent(const ProjectOpened&) override { refillRequested = true; }
            void onEvent(const EditorHistoryChanged&) override { refillRequested = true; }
            void onEvent(const OnMouseClick& event) override;
            void onEvent(const OnMouseRelease& event) override;

        private:
            struct Tile
            {
                EntityRef picture;
                EntityRef label;
            };

            void refill();

            /** @brief Loads the assets of the project the editor has not loaded yet */
            void loadNew();

            void placeSprite(const std::string& asset, float screenX, float screenY);

            MasterRenderer* renderer;

            /** @brief Per asset name, kept while the editor runs: a tile is shown or hidden, never rebuilt */
            std::map<std::string, Tile> tiles;
            std::set<std::string> loaded;

            std::string draggedAsset;

            bool refillRequested = false;
        };
    }
}
