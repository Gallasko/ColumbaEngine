#include "stdafx.h"

#include "Core/editorcore.h"

#include <sstream>

#include "logger.h"

namespace pg
{
    namespace editor
    {
        namespace
        {
            constexpr const char* DOM = "Editor core";

            // A float as the component proxies read it back
            std::string text(float value)
            {
                std::ostringstream out;
                out << value;

                return out.str();
            }
        }

        std::map<EditorKeyConfig, DefaultScancode> scancodeMap = {
            {EditorKeyConfig::Undo,      {"Undo", SDL_SCANCODE_Z, KMOD_CTRL}},
            {EditorKeyConfig::Redo,      {"Redo", SDL_SCANCODE_Y, KMOD_CTRL}},
            {EditorKeyConfig::Duplicate, {"Duplicate", SDL_SCANCODE_D, KMOD_CTRL}},
            {EditorKeyConfig::Delete,    {"Delete", SDL_SCANCODE_DELETE}},
            {EditorKeyConfig::Save,      {"Save", SDL_SCANCODE_S, KMOD_CTRL}},
        };

        void EditorCore::init()
        {
            history = std::make_unique<History>(*ecsRef);
        }

        void EditorCore::execute()
        {
            // An entity made during a pass exists from the next one: its creation is stored then
            if (pendingCreated.empty())
                return;

            std::vector<std::pair<_unique_id, std::string>> waiting;

            for (const auto& [id, label] : pendingCreated)
            {
                if (ecsRef->getEntity(id))
                    history->push(adoptEntity(*ecsRef, id, label));
                else
                    waiting.emplace_back(id, label);
            }

            pendingCreated = waiting;
        }

        void EditorCore::onEvent(const ConfiguredKeyEvent<EditorKeyConfig>& event)
        {
            switch (event.value)
            {
                case EditorKeyConfig::Undo: undo(); break;
                case EditorKeyConfig::Redo: redo(); break;
                case EditorKeyConfig::Duplicate: duplicateSelection(); break;
                case EditorKeyConfig::Delete: deleteSelection(); break;
                case EditorKeyConfig::Save: ecsRef->sendEvent(EditorSaveRequested{}); break;
            }
        }

        void EditorCore::onProcessEvent(const EndDragging& event)
        {
            if (event.startX == event.endX and event.startY == event.endY)
                return;

            history->beginGroup("Move");
            history->push(setField(event.id, "PositionComponent", "x", text(event.startX), text(event.endX)));
            history->push(setField(event.id, "PositionComponent", "y", text(event.startY), text(event.endY)));
            history->endGroup();

            changed();
        }

        void EditorCore::onProcessEvent(const EndResize& event)
        {
            history->beginGroup("Resize");
            history->push(setField(event.entityId, "PositionComponent", "x", text(event.startX), text(event.endX)));
            history->push(setField(event.entityId, "PositionComponent", "y", text(event.startY), text(event.endY)));
            history->push(setField(event.entityId, "PositionComponent", "width", text(event.startWidth), text(event.endWidth)));
            history->push(setField(event.entityId, "PositionComponent", "height", text(event.startHeight), text(event.endHeight)));
            history->endGroup();

            changed();
        }

        void EditorCore::onProcessEvent(const EndRotation& event)
        {
            history->push(setField(event.entityId, "PositionComponent", "rotation", text(event.startRotation), text(event.endRotation)));

            changed();
        }

        void EditorCore::onEvent(const EditorAttachComponent& event)
        {
            if (selected == 0)
            {
                LOG_INFO(DOM, "No entity selected to attach " << event.name << " to");
                return;
            }

            run(attachComponent(selected, event.name));
        }

        void EditorCore::undo()
        {
            if (history->undo())
                changed();
        }

        void EditorCore::redo()
        {
            if (history->redo())
                changed();
        }

        void EditorCore::duplicateSelection()
        {
            if (selected == 0 or not ecsRef->getEntity(selected))
                return;

            run(duplicateEntity(selected, duplicateStep, duplicateStep));
        }

        void EditorCore::deleteSelection()
        {
            if (selected == 0 or not ecsRef->getEntity(selected))
                return;

            run(deleteEntity(selected));

            selected = 0;
            ecsRef->sendEvent(InspectEvent{0});
        }

        void EditorCore::run(std::unique_ptr<Command> command)
        {
            history->execute(std::move(command));

            changed();
        }

        void EditorCore::changed()
        {
            ecsRef->sendEvent(EditorHistoryChanged{});
        }
    }
}
