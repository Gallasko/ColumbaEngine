#include "runner.h"

#include "state.h"

#include <chrono>
#include <iostream>

namespace writer
{
    std::vector<std::string> LineSplitter::feed(const std::string& chunk)
    {
        std::vector<std::string> lines;
        partial += chunk;
        size_t start = 0;
        size_t end = partial.find('\n');
        while (end != std::string::npos)
        {
            std::string line = partial.substr(start, end - start);
            if (not line.empty() and line.back() == '\r')
                line.pop_back();
            lines.push_back(line);
            start = end + 1;
            end = partial.find('\n', start);
        }
        partial.erase(0, start);
        return lines;
    }

    std::string LineSplitter::flush()
    {
        std::string rest;
        rest.swap(partial);
        if (not rest.empty() and rest.back() == '\r')
            rest.pop_back();
        return rest;
    }

    CommandRunner::CommandRunner(std::vector<std::string> prefix, std::vector<std::pair<std::string, std::string>> env)
        : prefix(std::move(prefix)), env(std::move(env))
    {
    }

    CommandRunner::~CommandRunner()
    {
        if (running.load())
        {
            // The pid is known once the child started; a command closed in its first moment waits for it
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            while (pid.load() == 0 and running.load() and std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));

            if (running.load() and pid.load() > 0)
            {
                std::string shown;
                for (const auto& arg : currentArgs)
                    shown += (shown.empty() ? "" : " ") + arg;
                std::cerr << "writer: stopped `article " << shown << "` as the app closed" << std::endl;
                pg::process::stop(pid.load());
            }
        }
        if (worker.joinable())
            worker.join();
    }

    bool CommandRunner::start(const std::vector<std::string>& args)
    {
        if (running.load())
            return false;
        if (worker.joinable())
            worker.join();

        running = true;
        pid = 0;
        currentArgs = args;

        std::vector<std::string> argv = prefix;
        argv.insert(argv.end(), args.begin(), args.end());

        worker = std::thread([this, argv, args]() {
            LineSplitter out, err;

            pg::process::Options options;
            options.env = env;
            options.ownGroup = true;
            options.onStart = [this](int started) { pid = started; };
            options.onOutput = [this, &out, &err](const std::string& chunk, bool isErr) {
                for (auto& line : (isErr ? err : out).feed(chunk))
                {
                    RunnerEvent event;
                    event.text = stripAnsi(line);
                    event.isErr = isErr;
                    push(std::move(event));
                }
            };

            pg::process::Result result = pg::process::run(argv, options);

            for (bool isErr : {false, true})
            {
                const std::string rest = (isErr ? err : out).flush();
                if (not rest.empty())
                {
                    RunnerEvent event;
                    event.text = stripAnsi(rest);
                    event.isErr = isErr;
                    push(std::move(event));
                }
            }

            RunnerEvent finished;
            finished.kind = RunnerEvent::Finished;
            finished.code = result.code;
            finished.output = result.out + result.err;
            finished.failed = commandFailed(result.code, finished.output);
            finished.args = args;

            // Not busy before Finished can be seen, so a command started on Finished is accepted
            pid = 0;
            running = false;
            push(std::move(finished));
        });
        return true;
    }

    std::vector<RunnerEvent> CommandRunner::poll()
    {
        std::vector<RunnerEvent> taken;
        std::lock_guard<std::mutex> guard(lock);
        taken.swap(events);
        return taken;
    }

    pg::process::Result CommandRunner::query(const std::vector<std::string>& args) const
    {
        std::vector<std::string> argv = prefix;
        argv.insert(argv.end(), args.begin(), args.end());
        pg::process::Options options;
        options.env = env;
        return pg::process::run(argv, options);
    }

    void CommandRunner::push(RunnerEvent event)
    {
        std::lock_guard<std::mutex> guard(lock);
        events.push_back(std::move(event));
    }
}
