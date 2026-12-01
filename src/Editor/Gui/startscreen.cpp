#include "stdafx.h"

#include "Gui/startscreen.h"

#include <filesystem>

#ifdef __linux__
#include <unistd.h>
#endif

#include "logger.h"
#include "Helpers/tinyfiledialogs.h"
#include "Input/inputcomponent.h"
#include "Project/projectapply.h"
#include "Renderer/renderer.h"
#include "Systems/windowrequests.h"
#include "UI/themesystem.h"
#include "UI/ttftext.h"

#include "Gui/editortheme.h"
#include "Gui/sceneview.h"
#include "Gui/assetpanel.h"

namespace pg
{
    namespace editor
    {
        namespace
        {
            constexpr const char* DOM = "Editor project";

            namespace fs = std::filesystem;
        }

        void ProjectSystem::init()
        {
            preferences = loadPreferences(preferencesPath());

            showStartScreen({});
        }

        void ProjectSystem::execute()
        {
            setupDone = true;

            if (not project)
                return;

            // The title follows the scene's saved state
            auto core = ecsRef->getSystem<EditorCore>();
            const bool dirty = core and session.dirty(*core->history);

            if (not titleShown or dirty != titleDirty)
            {
                titleDirty = dirty;
                updateTitle();
            }
        }

        void ProjectSystem::onEvent(const OpenProjectEvent& event)
        {
            if (project)
            {
                if (fs::path(event.folder) == fs::path(project->folder))
                    return;

                if (askToSave())
                    relaunch(event.folder);

                return;
            }

            // Past setup the project's components cannot join the running ECS: the editor starts again on it
            if (setupDone)
            {
                relaunch(event.folder);
                return;
            }

            open(event.folder);
        }

        void ProjectSystem::onEvent(const NewProjectDialog&)
        {
            const char* folder = tinyfd_selectFolderDialog("New project: an empty folder", nullptr);

            if (not folder)
                return;

            const char* name = tinyfd_inputBox("New project", "The project's name:", fs::path(folder).filename().string().c_str());

            if (not name)
                return;

            EditorProject created;
            std::string error;

            if (not createProject(folder, name, created, error))
            {
                showStartScreen({error});
                return;
            }

            ecsRef->sendEvent(OpenProjectEvent{created.folder});
        }

        void ProjectSystem::onEvent(const OpenProjectDialog&)
        {
            const char* folder = tinyfd_selectFolderDialog("Open a project folder", nullptr);

            if (folder)
                ecsRef->sendEvent(OpenProjectEvent{folder});
        }

        void ProjectSystem::onEvent(const CloseProjectEvent&)
        {
            if (project and askToSave())
                relaunch("");
        }

        void ProjectSystem::onEvent(const EditorSaveRequested&)
        {
            auto core = ecsRef->getSystem<EditorCore>();

            if (not project or not core)
                return;

            saveScene(*ecsRef, *project, session, *core->history);

            LOG_INFO(DOM, "Saved " << project->path("scenes/" + session.name + ".sz"));
        }

        void ProjectSystem::open(const std::string& folder)
        {
            EditorProject opened;
            std::vector<std::string> errors;

            if (not openProject(folder, opened, errors))
            {
                showStartScreen(errors);
                return;
            }

            // The editor reads its own res/ from its current folder: the project's paths are made absolute instead
            ProjectFile file = opened.file;

            for (auto& asset : file.assets)
            {
                asset.path = opened.path(asset.path);

                if (not asset.atlas.empty())
                    asset.atlas = opened.path(asset.atlas);
            }

            // The project's window settings are the game's, not the editor's: they go to requests nothing applies
            WindowRequests ignored;

            if (not applyProjectSetup(*ecsRef, *renderer, ignored, file, errors))
            {
                for (const auto& error : errors)
                    LOG_ERROR(DOM, error);
            }

            project = opened;
            hideStartScreen();

            for (const auto& asset : opened.file.assets)
                loadedAtOpen.insert(asset.name);

            if (not opened.file.scene.empty())
                loadScene(*ecsRef, *project, session, opened.file.scene);
            else
                session.name = "main";

            if (auto core = ecsRef->getSystem<EditorCore>())
                session.savedRevision = core->history->revision();

            addRecent(preferences, project->folder);
            savePreferences(preferencesPath(), preferences);

            ecsRef->sendEvent(GameFrameSize{static_cast<float>(opened.file.width), static_cast<float>(opened.file.height)});
            ecsRef->sendEvent(ProjectOpened{});
            applyGrid();

            titleShown = false;
        }

        void ProjectSystem::onEvent(const ToggleGridSnap&)
        {
            preferences.gridSnap = not preferences.gridSnap;
            applyGrid();
        }

        void ProjectSystem::onEvent(const AskGridStep&)
        {
            const char* answer = tinyfd_inputBox("Grid step", "World pixels between grid lines:", std::to_string(static_cast<int>(preferences.gridStep)).c_str());

            if (not answer)
                return;

            try
            {
                const float step = std::stof(answer);

                if (step > 0.0f)
                {
                    preferences.gridStep = step;
                    applyGrid();
                }
            }
            catch (const std::exception&)
            {
                LOG_ERROR(DOM, "Not a grid step: " << answer);
            }
        }

        void ProjectSystem::applyGrid()
        {
            ecsRef->sendEvent(GridSettings{preferences.gridStep, preferences.gridSnap});
            savePreferences(preferencesPath(), preferences);
        }

        bool ProjectSystem::askToSave()
        {
            auto core = ecsRef->getSystem<EditorCore>();

            if (not project or not core or not session.dirty(*core->history))
                return true;

            // 0 cancel, 1 yes, 2 no
            const int answer = tinyfd_messageBox("Unsaved scene", ("Save the changes to " + session.name + " first?").c_str(), "yesnocancel", "question", 1);

            if (answer == 0)
                return false;

            if (answer == 1)
                saveScene(*ecsRef, *project, session, *core->history);

            return true;
        }

        void ProjectSystem::relaunch(const std::string& folder)
        {
#ifdef __linux__
            std::error_code error;
            const auto self = fs::read_symlink("/proc/self/exe", error).string();

            if (error)
            {
                LOG_ERROR(DOM, "Cannot find the editor's own path to open another project");
                return;
            }

            std::vector<char*> argv;
            argv.push_back(const_cast<char*>(self.c_str()));

            if (not folder.empty())
                argv.push_back(const_cast<char*>(folder.c_str()));

            argv.push_back(nullptr);

            execv(self.c_str(), argv.data());

            LOG_ERROR(DOM, "Cannot relaunch the editor");
#else
            (void)folder;
            LOG_ERROR(DOM, "Opening another project needs a restart of the editor on this platform");
#endif
        }

        void ProjectSystem::showStartScreen(const std::vector<std::string>& errors)
        {
            hideStartScreen();

            auto theme = ecsRef->getSystem<ThemeSystem>();

            float y = 100.0f;

            auto add = [&](const std::string& text, float x, float scale, CallablePtr onClick) {
                auto item = makeEditorText(ecsRef, theme, x, y, 50.0f, "light", text, scale);

                if (onClick)
                    ecsRef->attach<MouseLeftClickComponent>(item.entity, onClick);

                startItems.push_back(item.entity.id);
                y += 40.0f * scale + 14.0f;
            };

            add("Columba editor", 80.0f, 1.0f, nullptr);
            add("New project...", 100.0f, 0.6f, makeCallable<NewProjectDialog>());
            add("Open folder...", 100.0f, 0.6f, makeCallable<OpenProjectDialog>());

            for (const auto& error : errors)
                add(error, 100.0f, 0.45f, nullptr);

            y += 20.0f;

            if (not preferences.recent.empty())
            {
                add("Recent", 80.0f, 0.5f, nullptr);

                for (const auto& folder : preferences.recent)
                    add(folder, 100.0f, 0.45f, makeCallable<OpenProjectEvent>(folder));
            }
        }

        void ProjectSystem::hideStartScreen()
        {
            for (auto id : startItems)
            {
                if (ecsRef->getEntity(id))
                    ecsRef->removeEntity(id);
            }

            startItems.clear();
        }

        void ProjectSystem::updateTitle()
        {
            if (not window or not project)
                return;

            window->setTitle(project->file.name + " - " + session.name + (titleDirty ? " *" : ""));
            titleShown = true;
        }
    }
}
