#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "ECS/entitysystem.h"

namespace pg
{
    namespace editor
    {
        class History;

        /** @brief One edit: done, undone, done again */
        struct Command
        {
            virtual ~Command() = default;

            virtual void execute(EntitySystem& ecs) = 0;
            virtual void undo(EntitySystem& ecs) = 0;

            /** @brief An entity this command names was re-created under a new id */
            virtual void remapId(_unique_id from, _unique_id to) { (void)from; (void)to; }

            /** @brief For the Edit menu: "Move", "Delete", "Import ball.png"... */
            virtual std::string label() const = 0;

            /** @brief Set by the history when the command is stored */
            History* history = nullptr;

        protected:
            /** @brief This command re-created `from` as `to`: it and every stored command follow */
            void followNewId(_unique_id from, _unique_id to);
        };

        /**
         * @brief The editor's one undo history
         *
         * Every edit is a command, so every edit can be undone. A group is one undo step, however many
         * commands it holds.
         */
        class History
        {
        public:
            explicit History(EntitySystem& ecs);
            ~History();

            /** @brief Runs the command and stores it; clears what could be redone */
            void execute(std::unique_ptr<Command> command);

            /** @brief Stores an edit already done (a drag that ended) without running it */
            void push(std::unique_ptr<Command> command);

            bool undo();
            bool redo();

            bool canUndo() const { return not undoStack.empty() and openGroups.empty(); }
            bool canRedo() const { return not redoStack.empty() and openGroups.empty(); }

            std::string undoLabel() const { return undoStack.empty() ? "" : undoStack.back()->label(); }
            std::string redoLabel() const { return redoStack.empty() ? "" : redoStack.back()->label(); }

            /** @brief The commands until the matching endGroup are one step; groups nest, the outermost is the step */
            void beginGroup(const std::string& label);
            void endGroup();

            /** @brief Over every stored command */
            void remapId(_unique_id from, _unique_id to);

            /** @brief Changes on every execute, push, undo and redo: a session compares it with the one it saved at */
            uint64_t revision() const { return currentRevision; }

        private:
            void store(std::unique_ptr<Command> command);

            EntitySystem& ecs;

            std::vector<std::unique_ptr<Command>> undoStack;
            std::vector<std::unique_ptr<Command>> redoStack;

            struct GroupCommand;
            std::vector<std::unique_ptr<GroupCommand>> openGroups;

            uint64_t currentRevision = 0;

            /** @brief The command being done or undone, out of both stacks meanwhile: it follows new ids too */
            Command* running = nullptr;
        };
    }
}
