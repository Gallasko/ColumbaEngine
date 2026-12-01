#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ECS/system.h"
#include "ECS/savemanager.h"
#include "Input/keyconfig.h"
#include "2D/position.h"

#include "Core/history.h"
#include "Core/commands.h"

namespace pg
{
    namespace editor
    {
        enum class EditorKeyConfig : uint8_t
        {
            Undo,
            Redo,
            Duplicate,
            Delete,
            Save,
        };

        extern std::map<EditorKeyConfig, DefaultScancode> scancodeMap;

        /** @brief Show this entity in the inspector, and make it the selection (0: none) */
        struct InspectEvent { _unique_id id; };

        /** @brief A move by the mouse ended */
        struct EndDragging
        {
            _unique_id id;
            float startX, startY;
            float endX, endY;
        };

        /** @brief Attach a component to the selected entity, by the name scripts attach it by */
        struct EditorAttachComponent
        {
            EditorAttachComponent(const std::string& name, _unique_id id) : name(name), id(id) {}
            EditorAttachComponent(const EditorAttachComponent& rhs) : name(rhs.name), id(rhs.id) {}

            EditorAttachComponent& operator=(const EditorAttachComponent& rhs)
            {
                name = rhs.name;
                id = rhs.id;

                return *this;
            }

            std::string name;
            _unique_id id;
        };

        /** @brief A scene entity made by an editor tool this pass: its creation is stored once it exists */
        struct EditorEntityCreated
        {
            _unique_id id;
            std::string label;
        };

        /** @brief After an undo, a redo or an edit made through the history: what shows the scene refreshes */
        struct EditorHistoryChanged {};

        /** @brief Save the open scene (Ctrl+S, File > Save) */
        struct EditorSaveRequested {};

        /**
         * @brief The editor's state: the one history and the selection
         *
         * Editor systems reach it with ecsRef->getSystem<EditorCore>() and call history->execute or
         * history->push directly: a command is a unique_ptr, an event is copied.
         */
        struct EditorCore : public System<
            Listener<ConfiguredKeyEvent<EditorKeyConfig>>,
            QueuedListener<EndDragging>, QueuedListener<EndResize>, QueuedListener<EndRotation>,
            Listener<InspectEvent>, Listener<EditorAttachComponent>, Listener<EditorEntityCreated>,
            InitSys>
        {
            std::string getSystemName() const override { return "Editor Core"; }

            void init() override;

            void execute() override;

            void onEvent(const ConfiguredKeyEvent<EditorKeyConfig>& event) override;

            void onProcessEvent(const EndDragging& event) override;
            void onProcessEvent(const EndResize& event) override;
            void onProcessEvent(const EndRotation& event) override;

            void onEvent(const InspectEvent& event) override { selected = event.id; }

            void onEvent(const EditorAttachComponent& event) override;

            void onEvent(const EditorEntityCreated& event) override { pendingCreated.emplace_back(event.id, event.label); }

            void undo();
            void redo();

            /** @brief A copy of the selection, one duplicate step down and right */
            void duplicateSelection();

            void deleteSelection();

            /** @brief Runs `command` through the history and tells the views */
            void run(std::unique_ptr<Command> command);

            std::unique_ptr<History> history;

            _unique_id selected = 0;

            /** @brief How far a duplicate lands from its source */
            float duplicateStep = 16.0f;

        private:
            void changed();

            std::vector<std::pair<_unique_id, std::string>> pendingCreated;
        };
    }
}
