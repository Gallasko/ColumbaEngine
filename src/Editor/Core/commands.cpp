#include "stdafx.h"

#include "Core/commands.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <set>

#include "logger.h"
#include "serialization.h"
#include "Compiler/componentattach.h"
#include "Compiler/componentproxy.h"
#include "Compiler/vm.h"
#include "Scene/scenemanager.h"
#include "2D/position.h"

namespace pg
{
    namespace editor
    {
        namespace
        {
            constexpr const char* DOM = "Editor commands";

            namespace fs = std::filesystem;

            // The entity's components from `snapshot`, its Position moved by (dx, dy)
            EntityRef restore(EntitySystem& ecs, const std::string& snapshot, float dx = 0.0f, float dy = 0.0f)
            {
                UnserializedObject saved(snapshot, "entity");

                auto entity = ecs.createEntity();

                for (const auto& child : saved.children)
                {
                    if (not child.isClassObject())
                        continue;

                    if ((dx != 0.0f or dy != 0.0f) and child.getObjectType() == PositionComponent::getType())
                    {
                        auto position = deserialize<PositionComponent>(child);
                        position.x += dx;
                        position.y += dy;

                        ecs.attach<PositionComponent>(entity, position);
                    }
                    else
                        ecs.deserializeComponent(entity, child);
                }

                if (not entity->has<SceneElement>())
                    ecs.attach<SceneElement>(entity);

                return entity;
            }

            // The type a component is stored and detached by, from the name scripts attach it by
            std::string typeNameOf(const std::string& attachName)
            {
                static const std::map<std::string, std::string> names = {
                    {"Position", "PositionComponent"},
                    {"Texture2D", "Texture2DComponent"},
                    {"Collision", "CollisionComponent"},
                    {"Viewport", "ViewportComponent"},
                };

                auto it = names.find(attachName);

                return it == names.end() ? attachName : it->second;
            }

            bool hasComponentNamed(EntitySystem& ecs, Entity* entity, const std::string& typeName)
            {
                for (const auto& componentId : entity->componentList)
                {
                    if (ecs.getComponentRegistry()->getComponentTypeName(componentId) == typeName)
                        return true;
                }

                // A script component is found by its name
                return ecs.getComponentRegistry()->hasStandardComponent(typeName) and ecs.getComponent(typeName, entity->id) != nullptr;
            }

            // The attach handlers read their arguments through a VM; with none given, any VM does
            VM& scratchVm()
            {
                static std::unique_ptr<VM> vm = std::make_unique<VM>();

                return *vm;
            }

            std::optional<std::string> readFile(const std::string& path)
            {
                std::error_code error;

                if (not fs::is_regular_file(path, error))
                    return std::nullopt;

                std::ifstream file(path, std::ios::binary);

                return std::string(std::istreambuf_iterator<char>(file), {});
            }

            // `contents`, or no file at all
            void putFile(const std::string& path, const std::optional<std::string>& contents)
            {
                std::error_code error;

                if (not contents)
                {
                    fs::remove(path, error);
                    return;
                }

                std::ofstream file(path, std::ios::binary | std::ios::trunc);
                file << *contents;

                if (not file)
                    LOG_ERROR(DOM, "Cannot write " << path);
            }

            struct SetFieldCommand : public Command
            {
                SetFieldCommand(_unique_id id, std::string component, std::string field, std::string before, std::string after) :
                    id(id), component(std::move(component)), field(std::move(field)), before(std::move(before)), after(std::move(after)) {}

                void apply(EntitySystem& ecs, const std::string& value)
                {
                    auto metadata = ComponentProxyRegistry::instance().findMetadata(component);

                    if (metadata and metadata->retriever)
                    {
                        void* pointer = metadata->retriever(&ecs, id);
                        auto property = metadata->findProperty(field);

                        if (pointer and property and property->sSetter)
                        {
                            property->sSetter(pointer, value);
                            return;
                        }
                    }

                    LOG_ERROR(DOM, "Cannot set " << component << "." << field << " of entity " << id);
                }

                void execute(EntitySystem& ecs) override { apply(ecs, after); }
                void undo(EntitySystem& ecs) override { apply(ecs, before); }

                void remapId(_unique_id from, _unique_id to) override
                {
                    if (id == from)
                        id = to;
                }

                std::string label() const override { return "Change " + field; }

                _unique_id id;
                std::string component, field, before, after;
            };

            struct CreateEntityCommand : public Command
            {
                CreateEntityCommand(std::string snapshot, std::string name) : snapshot(std::move(snapshot)), name(std::move(name)) {}

                void execute(EntitySystem& ecs) override
                {
                    auto old = id;
                    id = restore(ecs, snapshot, dx, dy).id;

                    if (old != 0)
                        followNewId(old, id);
                }

                void undo(EntitySystem& ecs) override
                {
                    ecs.removeEntity(id);
                }

                void remapId(_unique_id from, _unique_id to) override
                {
                    if (id == from)
                        id = to;
                }

                std::string label() const override { return name; }

                std::string snapshot;
                std::string name;
                float dx = 0.0f, dy = 0.0f;
                _unique_id id = 0;
            };

            struct DeleteEntityCommand : public Command
            {
                explicit DeleteEntityCommand(_unique_id id) : id(id) {}

                void execute(EntitySystem& ecs) override
                {
                    snapshot = snapshotEntity(ecs, id);
                    ecs.removeEntity(id);
                }

                void undo(EntitySystem& ecs) override
                {
                    auto old = id;
                    id = restore(ecs, snapshot).id;

                    followNewId(old, id);
                }

                void remapId(_unique_id from, _unique_id to) override
                {
                    if (id == from)
                        id = to;
                }

                std::string label() const override { return "Delete"; }

                _unique_id id;
                std::string snapshot;
            };

            struct DuplicateEntityCommand : public CreateEntityCommand
            {
                DuplicateEntityCommand(_unique_id source, float offsetX, float offsetY) : CreateEntityCommand("", "Duplicate"), source(source)
                {
                    dx = offsetX;
                    dy = offsetY;
                }

                void execute(EntitySystem& ecs) override
                {
                    // The source as it is when first duplicated; a redo makes the same copy again
                    if (snapshot.empty())
                        snapshot = snapshotEntity(ecs, source);

                    CreateEntityCommand::execute(ecs);
                }

                void remapId(_unique_id from, _unique_id to) override
                {
                    CreateEntityCommand::remapId(from, to);

                    if (source == from)
                        source = to;
                }

                _unique_id source;
            };

            struct AttachComponentCommand : public Command
            {
                AttachComponentCommand(_unique_id id, std::string component) : id(id), component(std::move(component)) {}

                void execute(EntitySystem& ecs) override
                {
                    auto entity = ecs.getEntity(id);

                    if (not entity)
                    {
                        LOG_ERROR(DOM, "No entity " << id << " to attach " << component << " to");
                        return;
                    }

                    // While the ECS runs an attach is only queued: the type is known by its name, not found in the entity
                    typeName = typeNameOf(component);
                    attached = false;

                    if (hasComponentNamed(ecs, entity, typeName))
                    {
                        LOG_INFO(DOM, "Entity " << id << " has a " << typeName << " already");
                        return;
                    }

                    if (auto handler = ComponentAttachRegistry::instance().findHandler(component))
                        handler(&scratchVm(), &ecs, entity, 0, nullptr);
                    else if (ecs.getComponentRegistry()->hasStandardComponent(component))
                        ecs._attach(EntityRef(entity), component);
                    else
                    {
                        LOG_ERROR(DOM, "No component named " << component);
                        return;
                    }

                    attached = true;
                }

                void undo(EntitySystem& ecs) override
                {
                    if (not attached)
                        return;

                    if (auto entity = ecs.getEntity(id))
                        ecs.detach(typeName, EntityRef(entity));
                }

                void remapId(_unique_id from, _unique_id to) override
                {
                    if (id == from)
                        id = to;
                }

                std::string label() const override { return "Add " + component; }

                _unique_id id;
                std::string component;
                std::string typeName;
                bool attached = false;
            };

            struct DetachComponentCommand : public Command
            {
                DetachComponentCommand(_unique_id id, std::string component) : id(id), component(std::move(component)) {}

                void execute(EntitySystem& ecs) override
                {
                    auto entity = ecs.getEntity(id);

                    if (not entity)
                        return;

                    snapshot = snapshotEntity(ecs, id);
                    ecs.detach(component, EntityRef(entity));
                }

                void undo(EntitySystem& ecs) override
                {
                    auto entity = ecs.getEntity(id);

                    if (not entity)
                        return;

                    UnserializedObject saved(snapshot, "entity");

                    for (const auto& child : saved.children)
                    {
                        if (child.isClassObject() and child.getObjectType() == component)
                            ecs.deserializeComponent(EntityRef(entity), child);
                    }
                }

                void remapId(_unique_id from, _unique_id to) override
                {
                    if (id == from)
                        id = to;
                }

                std::string label() const override { return "Remove " + component; }

                _unique_id id;
                std::string component;
                std::string snapshot;
            };

            struct WriteFileCommand : public Command
            {
                WriteFileCommand(std::string path, std::optional<std::string> after) : path(std::move(path)), after(std::move(after)) {}

                void execute(EntitySystem&) override
                {
                    if (not captured)
                    {
                        before = readFile(path);
                        captured = true;
                    }

                    putFile(path, after);
                }

                void undo(EntitySystem&) override { putFile(path, before); }

                std::string label() const override { return "Write " + fs::path(path).filename().string(); }

                std::string path;
                std::optional<std::string> after;
                std::optional<std::string> before;
                bool captured = false;
            };

            struct CopyFileCommand : public Command
            {
                CopyFileCommand(std::string from, std::string to) : from(std::move(from)), to(std::move(to)) {}

                void execute(EntitySystem&) override
                {
                    if (not captured)
                    {
                        before = readFile(to);
                        captured = true;
                    }

                    std::error_code error;
                    fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);

                    if (error)
                        LOG_ERROR(DOM, "Cannot copy " << from << " to " << to << ": " << error.message());
                }

                void undo(EntitySystem&) override { putFile(to, before); }

                std::string label() const override { return "Copy " + fs::path(from).filename().string(); }

                std::string from, to;
                std::optional<std::string> before;
                bool captured = false;
            };
        }

        std::string snapshotEntity(EntitySystem& ecs, _unique_id id)
        {
            auto entity = ecs.getEntity(id);

            if (not entity)
                return "";

            Archive archive;
            serialize(archive, "entity", *entity);

            return archive.container.str();
        }

        _unique_id restoreEntity(EntitySystem& ecs, const std::string& snapshot)
        {
            return restore(ecs, snapshot).id;
        }

        std::unique_ptr<Command> setField(_unique_id id, std::string component, std::string field, std::string before, std::string after)
        {
            return std::make_unique<SetFieldCommand>(id, std::move(component), std::move(field), std::move(before), std::move(after));
        }

        std::unique_ptr<Command> createEntity(std::string serializedEntity)
        {
            return std::make_unique<CreateEntityCommand>(std::move(serializedEntity), "Create");
        }

        std::unique_ptr<Command> adoptEntity(EntitySystem& ecs, _unique_id id, std::string label)
        {
            auto command = std::make_unique<CreateEntityCommand>(snapshotEntity(ecs, id), std::move(label));
            command->id = id;

            return command;
        }

        std::unique_ptr<Command> deleteEntity(_unique_id id)
        {
            return std::make_unique<DeleteEntityCommand>(id);
        }

        std::unique_ptr<Command> duplicateEntity(_unique_id id, float dx, float dy)
        {
            return std::make_unique<DuplicateEntityCommand>(id, dx, dy);
        }

        std::unique_ptr<Command> attachComponent(_unique_id id, std::string component)
        {
            return std::make_unique<AttachComponentCommand>(id, std::move(component));
        }

        std::unique_ptr<Command> detachComponent(_unique_id id, std::string component)
        {
            return std::make_unique<DetachComponentCommand>(id, std::move(component));
        }

        std::unique_ptr<Command> writeFile(std::string path, std::optional<std::string> after)
        {
            return std::make_unique<WriteFileCommand>(std::move(path), std::move(after));
        }

        std::unique_ptr<Command> copyFile(std::string from, std::string to)
        {
            return std::make_unique<CopyFileCommand>(std::move(from), std::move(to));
        }
    }
}
