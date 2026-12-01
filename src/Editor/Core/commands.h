#pragma once

#include <memory>
#include <optional>
#include <string>

#include "Core/history.h"

namespace pg
{
    namespace editor
    {
        /** @brief One entity as serialize(Entity) writes it: what a delete keeps and a create makes from */
        std::string snapshotEntity(EntitySystem& ecs, _unique_id id);

        /** @brief A new scene entity (it gets SceneElement) with the components of `snapshot`; its id */
        _unique_id restoreEntity(EntitySystem& ecs, const std::string& snapshot);

        /** @brief A field of a component, as text through the component proxies (`component` is its type name: "PositionComponent") */
        std::unique_ptr<Command> setField(_unique_id id, std::string component, std::string field, std::string before, std::string after);

        /** @brief A scene entity made from `serializedEntity` (one entity as serialize(Entity) writes it) */
        std::unique_ptr<Command> createEntity(std::string serializedEntity);

        /** @brief The creation of an entity already made, to store with History::push: its undo removes it, its redo makes it again */
        std::unique_ptr<Command> adoptEntity(EntitySystem& ecs, _unique_id id, std::string label);

        /** @brief Keeps the serialized entity, to bring it back on undo */
        std::unique_ptr<Command> deleteEntity(_unique_id id);

        /** @brief A copy of the entity, moved by (dx, dy) */
        std::unique_ptr<Command> duplicateEntity(_unique_id id, float dx, float dy);

        /** @brief `component` is the name scripts attach it by ("Simple2DObject", "Position", "Texture2D") */
        std::unique_ptr<Command> attachComponent(_unique_id id, std::string component);

        /** @brief `component` is its type name; keeps its fields for undo */
        std::unique_ptr<Command> detachComponent(_unique_id id, std::string component);

        /** @brief Writes `after` to `path`, or deletes it on nullopt; undo puts back what was there, or that nothing was */
        std::unique_ptr<Command> writeFile(std::string path, std::optional<std::string> after);

        /** @brief Copies `from` to `to`; undo puts back what `to` was, or removes it */
        std::unique_ptr<Command> copyFile(std::string from, std::string to);
    }
}
