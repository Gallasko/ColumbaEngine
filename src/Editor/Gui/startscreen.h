#pragma once

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "ECS/system.h"

#include "Core/editorcore.h"
#include "Core/editorproject.h"
#include "Core/scenesession.h"

namespace pg
{
    class MasterRenderer;
    struct WindowRequests;

    namespace editor
    {
        /** @brief Open the project in `folder` (a project already open: relaunch the editor on it) */
        struct OpenProjectEvent
        {
            OpenProjectEvent(const std::string& folder) : folder(folder) {}

            std::string folder;
        };

        /** @brief Ask for a folder and a name, and make a project there */
        struct NewProjectDialog {};

        /** @brief Ask for a project folder and open it */
        struct OpenProjectDialog {};

        /** @brief Back to the start screen (relaunches the editor with no project) */
        struct CloseProjectEvent {};

        /** @brief View > Grid: snapping on or off */
        struct ToggleGridSnap {};

        /** @brief View > Grid step...: ask for the step */
        struct AskGridStep {};

        /**
         * @brief The open project, its scene and the start screen
         *
         * One project per editor run: the project's components and assets are loaded into the editor's ECS, so
         * another project relaunches the editor on it (after asking to save a changed scene).
         */
        struct ProjectSystem : public System<
            Listener<OpenProjectEvent>, Listener<NewProjectDialog>, Listener<OpenProjectDialog>,
            Listener<CloseProjectEvent>, Listener<EditorSaveRequested>,
            Listener<ToggleGridSnap>, Listener<AskGridStep>, InitSys>
        {
            ProjectSystem(MasterRenderer* renderer, WindowRequests* window) : renderer(renderer), window(window) {}

            std::string getSystemName() const override { return "Editor Project"; }

            void init() override;

            void execute() override;

            void onEvent(const OpenProjectEvent& event) override;
            void onEvent(const NewProjectDialog& event) override;
            void onEvent(const OpenProjectDialog& event) override;
            void onEvent(const CloseProjectEvent& event) override;
            void onEvent(const EditorSaveRequested& event) override;
            void onEvent(const ToggleGridSnap& event) override;
            void onEvent(const AskGridStep& event) override;

            std::optional<EditorProject> project;
            SceneSession session;
            Preferences preferences;

            /** @brief The assets the opening loaded (the asset panel loads the ones imported after) */
            std::set<std::string> loadedAtOpen;

        private:
            void open(const std::string& folder);

            /** @brief False when the user cancelled */
            bool askToSave();

            void relaunch(const std::string& folder);

            void showStartScreen(const std::vector<std::string>& errors);
            void hideStartScreen();

            void updateTitle();

            /** @brief The grid preferences to the scene view, and saved */
            void applyGrid();

            MasterRenderer* renderer;
            WindowRequests* window;

            std::vector<_unique_id> startItems;

            bool titleDirty = false;
            bool titleShown = false;

            /** @brief The first pass ran: a project opened now relaunches the editor */
            bool setupDone = false;
        };
    }
}
