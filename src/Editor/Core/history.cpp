#include "stdafx.h"

#include "Core/history.h"

namespace pg
{
    namespace editor
    {
        void Command::followNewId(_unique_id from, _unique_id to)
        {
            remapId(from, to);

            if (history)
                history->remapId(from, to);
        }

        /** @brief Commands done as one step: in order, undone in reverse */
        struct History::GroupCommand : public Command
        {
            explicit GroupCommand(const std::string& name) : name(name) {}

            void execute(EntitySystem& ecs) override
            {
                for (auto& command : commands)
                    command->execute(ecs);
            }

            void undo(EntitySystem& ecs) override
            {
                for (auto it = commands.rbegin(); it != commands.rend(); ++it)
                    (*it)->undo(ecs);
            }

            void remapId(_unique_id from, _unique_id to) override
            {
                for (auto& command : commands)
                    command->remapId(from, to);
            }

            std::string label() const override { return name; }

            std::string name;
            std::vector<std::unique_ptr<Command>> commands;
        };

        History::History(EntitySystem& ecs) : ecs(ecs) {}

        History::~History() = default;

        void History::execute(std::unique_ptr<Command> command)
        {
            command->history = this;

            running = command.get();
            command->execute(ecs);
            running = nullptr;

            store(std::move(command));
        }

        void History::push(std::unique_ptr<Command> command)
        {
            command->history = this;

            store(std::move(command));
        }

        void History::store(std::unique_ptr<Command> command)
        {
            if (not openGroups.empty())
            {
                openGroups.back()->commands.push_back(std::move(command));
                return;
            }

            undoStack.push_back(std::move(command));
            redoStack.clear();

            ++currentRevision;
        }

        bool History::undo()
        {
            if (not canUndo())
                return false;

            auto command = std::move(undoStack.back());
            undoStack.pop_back();

            running = command.get();
            command->undo(ecs);
            running = nullptr;

            redoStack.push_back(std::move(command));

            ++currentRevision;

            return true;
        }

        bool History::redo()
        {
            if (not canRedo())
                return false;

            auto command = std::move(redoStack.back());
            redoStack.pop_back();

            running = command.get();
            command->execute(ecs);
            running = nullptr;

            undoStack.push_back(std::move(command));

            ++currentRevision;

            return true;
        }

        void History::beginGroup(const std::string& label)
        {
            auto group = std::make_unique<GroupCommand>(label);
            group->history = this;

            openGroups.push_back(std::move(group));
        }

        void History::endGroup()
        {
            if (openGroups.empty())
                return;

            auto group = std::move(openGroups.back());
            openGroups.pop_back();

            // An empty step is no step
            if (group->commands.empty())
                return;

            store(std::move(group));
        }

        void History::remapId(_unique_id from, _unique_id to)
        {
            for (auto& command : undoStack)
                command->remapId(from, to);

            for (auto& command : redoStack)
                command->remapId(from, to);

            for (auto& group : openGroups)
                group->remapId(from, to);

            if (running)
                running->remapId(from, to);
        }
    }
}
