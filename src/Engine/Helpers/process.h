#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace pg
{
    /**
     * Running a program from C++, with no VM: the spawn code of os.call, shared by the command-line
     * tools and the Writer app. Like the os module, it is compiled only into the targets that need
     * it, never into an engine library a game links.
     *
     *   auto r = process::run({"git", "log", "--oneline", "-5"}, {});   // r.code, r.out, r.err
     *
     * argv[0] is looked up in PATH. A program that cannot start gives 127 and the reason in err; one
     * killed by a signal gives 128 + the signal. On Windows argv[0] is found as CreateProcess finds it
     * (.exe added), each child runs in a job of its own, and one stop() ended gives 128 + 15.
     */
    namespace process
    {
        struct Options
        {
            std::string input;                                         // written to stdin, then closed
            std::string cwd;                                           // "" = this process's
            std::vector<std::pair<std::string, std::string>> env;      // added to, or replacing in, this environment
            std::function<void(const std::string& chunk, bool isErr)> onOutput;   // as output arrives, on the calling thread
            std::function<void(int pid)> onStart;                      // the child's pid, once started
            bool ownGroup = false;                                     // the child leads a new process group
        };

        struct Result
        {
            int code = -1;
            std::string out, err;
        };

        // Runs argv to its end; out and err are filled even when onOutput is given
        Result run(const std::vector<std::string>& argv, const Options& options);

        // Runs a command line through the system's shell, as run does: /bin/sh -c on POSIX, cmd.exe /d /s /c on
        // Windows (COMSPEC's), the line given to it as it is
        Result runShell(const std::string& line, const Options& options);

        // Starts argv detached: its own process group, stdio to /dev/null. The pid, or -1
        int start(const std::vector<std::string>& argv, const std::string& cwd);

        // SIGTERM to the process group `pid` leads, SIGKILL after 3 s; the leader reaped
        void stop(int pid);
    }
}
