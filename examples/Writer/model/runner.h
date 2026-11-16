#pragma once

#include "Helpers/process.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The `article` commands, run one at a time on a worker thread; what they print reaches the main
// thread line by line through poll()
namespace writer
{
    // Chunks of output cut into lines; "\r\n" ends a line as "\n" does
    struct LineSplitter
    {
        std::vector<std::string> feed(const std::string& chunk);
        std::string flush();        // the unfinished line, emptied

        std::string partial;
    };

    struct RunnerEvent
    {
        enum Kind { Line, Finished };
        Kind kind = Line;
        std::string text;           // Line: one line, colour codes removed
        bool isErr = false;
        int code = 0;               // Finished
        bool failed = false;
        std::string output;         // Finished: all it printed, out then err
        std::vector<std::string> args;
    };

    class CommandRunner
    {
    public:
        // prefix: what comes before the command's arguments ({bootstrap, article.pg}); env: added
        // to every command's environment
        CommandRunner(std::vector<std::string> prefix, std::vector<std::pair<std::string, std::string>> env);

        // A command still running is stopped (its whole process group), and stderr says so
        ~CommandRunner();

        CommandRunner(const CommandRunner&) = delete;
        CommandRunner& operator=(const CommandRunner&) = delete;

        // False while one runs
        bool start(const std::vector<std::string>& args);
        bool busy() const { return running.load(); }

        // What arrived since the last poll; never waits
        std::vector<RunnerEvent> poll();

        // A query, run now on the calling thread whether a command runs or not
        pg::process::Result query(const std::vector<std::string>& args) const;

    private:
        void push(RunnerEvent event);

        std::vector<std::string> prefix;
        std::vector<std::pair<std::string, std::string>> env;

        std::thread worker;
        std::atomic<bool> running{false};
        std::atomic<int> pid{0};
        std::vector<std::string> currentArgs;

        std::mutex lock;
        std::vector<RunnerEvent> events;
    };
}
