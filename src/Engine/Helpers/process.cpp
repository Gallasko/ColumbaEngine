#include "process.h"

#include <chrono>
#include <thread>

#ifndef _WIN32
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char** environ;
#endif

namespace pg
{
    namespace process
    {
#ifndef _WIN32
        namespace
        {
            // A pipe whose ends are not passed on to the commands this process starts
            bool openPipe(int ends[2])
            {
#ifdef __linux__
                return pipe2(ends, O_CLOEXEC) == 0;
#else
                if (pipe(ends) != 0)
                    return false;
                fcntl(ends[0], F_SETFD, FD_CLOEXEC);
                fcntl(ends[1], F_SETFD, FD_CLOEXEC);
                return true;
#endif
            }

            void closeEnd(int& fd)
            {
                if (fd >= 0)
                {
                    close(fd);
                    fd = -1;
                }
            }

            // Writes `input` to the command and reads what it writes, together, until both its outputs
            // end: written and read one after the other, a large input and a large output would each
            // wait for the other. SIGPIPE (a command that stops reading) is blocked here and seen as EPIPE
            void exchange(int& in, int& out, int& err, const std::string& input, Result& result, const Options& options)
            {
                sigset_t pipeSignal, previous;
                sigemptyset(&pipeSignal);
                sigaddset(&pipeSignal, SIGPIPE);
                pthread_sigmask(SIG_BLOCK, &pipeSignal, &previous);

                for (int fd : {in, out, err})
                    if (fd >= 0)
                        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);

                size_t written = 0;
                if (input.empty())
                    closeEnd(in);

                char buffer[65536];

                while (in >= 0 or out >= 0 or err >= 0)
                {
                    pollfd watched[3];
                    int count = 0;
                    int* owners[3];

                    if (in >= 0)  { watched[count] = {in, POLLOUT, 0};  owners[count++] = &in; }
                    if (out >= 0) { watched[count] = {out, POLLIN, 0};  owners[count++] = &out; }
                    if (err >= 0) { watched[count] = {err, POLLIN, 0};  owners[count++] = &err; }

                    if (poll(watched, count, -1) < 0)
                    {
                        if (errno == EINTR)
                            continue;
                        break;
                    }

                    for (int i = 0; i < count; ++i)
                    {
                        int& fd = *owners[i];
                        if (watched[i].revents == 0 or fd < 0)
                            continue;

                        if (&fd == &in)
                        {
                            const size_t left = input.size() - written;
                            const ssize_t n = write(fd, input.data() + written, left < sizeof(buffer) ? left : sizeof(buffer));
                            if (n > 0)
                            {
                                written += static_cast<size_t>(n);
                                if (written == input.size())
                                    closeEnd(fd);
                            }
                            else if (n < 0 and errno != EAGAIN and errno != EINTR)
                                closeEnd(fd); // EPIPE: the command does not want the rest
                            continue;
                        }

                        const ssize_t n = read(fd, buffer, sizeof(buffer));
                        if (n > 0)
                        {
                            const bool isErr = &fd == &err;
                            (isErr ? result.err : result.out).append(buffer, static_cast<size_t>(n));
                            if (options.onOutput)
                                options.onOutput(std::string(buffer, static_cast<size_t>(n)), isErr);
                        }
                        else if (n == 0 or (errno != EAGAIN and errno != EINTR))
                            closeEnd(fd);
                    }
                }

                // A SIGPIPE raised while it was blocked is taken here, so it never reaches the process
                sigset_t pending;
                sigpending(&pending);
                if (sigismember(&pending, SIGPIPE))
                {
#ifdef __linux__
                    const timespec now = {0, 0};
                    sigtimedwait(&pipeSignal, nullptr, &now);
#else
                    // macOS has no sigtimedwait; SIGPIPE is pending, so sigwait returns at once
                    int taken = 0;
                    sigwait(&pipeSignal, &taken);
#endif
                }

                pthread_sigmask(SIG_SETMASK, &previous, nullptr);
            }

            // This environment with `changes` added or replacing a variable of the same name
            std::vector<std::string> environmentWith(const std::vector<std::pair<std::string, std::string>>& changes)
            {
                std::vector<std::string> entries;
                for (char** e = environ; e and *e; ++e)
                {
                    const std::string entry = *e;
                    bool replaced = false;
                    for (const auto& [name, value] : changes)
                        if (entry.compare(0, name.size() + 1, name + "=") == 0)
                            replaced = true;
                    if (not replaced)
                        entries.push_back(entry);
                }
                for (const auto& [name, value] : changes)
                    entries.push_back(name + "=" + value);
                return entries;
            }

            std::vector<char*> pointersTo(std::vector<std::string>& parts)
            {
                std::vector<char*> pointers;
                for (auto& part : parts)
                    pointers.push_back(part.data());
                pointers.push_back(nullptr);
                return pointers;
            }

            // The child starts with SIGPIPE at its default and this thread's signal mask, whatever
            // this process does with them; in a new process group when asked
            void initAttributes(posix_spawnattr_t& attributes, bool ownGroup)
            {
                posix_spawnattr_init(&attributes);
                sigset_t defaults, mask;
                sigemptyset(&defaults);
                sigaddset(&defaults, SIGPIPE);
                pthread_sigmask(SIG_SETMASK, nullptr, &mask);
                posix_spawnattr_setsigdefault(&attributes, &defaults);
                posix_spawnattr_setsigmask(&attributes, &mask);
                short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
                if (ownGroup)
                {
                    flags |= POSIX_SPAWN_SETPGROUP;
                    posix_spawnattr_setpgroup(&attributes, 0);
                }
                posix_spawnattr_setflags(&attributes, flags);
            }

            bool alive(int pid)
            {
                return kill(-pid, 0) == 0 or kill(pid, 0) == 0;
            }
        }
#endif

        Result run(const std::vector<std::string>& argv, const Options& options)
        {
            Result result;
#ifdef _WIN32
            (void)argv;
            (void)options;
            result.code = 127;
            result.err = "process::run is not available on Windows yet";
            return result;
#else
            if (argv.empty())
            {
                result.code = 127;
                result.err = "process::run: no program given";
                return result;
            }

            if (not options.cwd.empty())
            {
                struct stat info;
                if (stat(options.cwd.c_str(), &info) != 0 or not S_ISDIR(info.st_mode))
                {
                    result.code = 127;
                    result.err = "cannot run in '" + options.cwd + "': not a folder";
                    return result;
                }
            }

            int in[2] = {-1, -1}, out[2] = {-1, -1}, err[2] = {-1, -1};
            if (not openPipe(in) or not openPipe(out) or not openPipe(err))
            {
                const std::string reason = std::strerror(errno);
                for (int* ends : {in, out, err})
                {
                    closeEnd(ends[0]);
                    closeEnd(ends[1]);
                }
                result.code = 127;
                result.err = "cannot open pipes: " + reason;
                return result;
            }

            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
            posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
            posix_spawn_file_actions_adddup2(&actions, err[1], STDERR_FILENO);
            if (not options.cwd.empty())
                posix_spawn_file_actions_addchdir_np(&actions, options.cwd.c_str());

            posix_spawnattr_t attributes;
            initAttributes(attributes, options.ownGroup);

            std::vector<std::string> args = argv;
            std::vector<char*> pointers = pointersTo(args);
            std::vector<std::string> envEntries;
            std::vector<char*> envPointers;
            char** envp = environ;
            if (not options.env.empty())
            {
                envEntries = environmentWith(options.env);
                envPointers = pointersTo(envEntries);
                envp = envPointers.data();
            }

            pid_t pid = 0;
            const int spawned = posix_spawnp(&pid, pointers[0], &actions, &attributes, pointers.data(), envp);

            posix_spawn_file_actions_destroy(&actions);
            posix_spawnattr_destroy(&attributes);

            closeEnd(in[0]);
            closeEnd(out[1]);
            closeEnd(err[1]);

            if (spawned != 0)
            {
                closeEnd(in[1]);
                closeEnd(out[0]);
                closeEnd(err[0]);
                result.code = 127;
                result.err = "cannot start " + argv[0] + ": " + std::strerror(spawned);
                return result;
            }

            if (options.onStart)
                options.onStart(static_cast<int>(pid));

            exchange(in[1], out[0], err[0], options.input, result, options);

            int status = 0;
            while (waitpid(pid, &status, 0) < 0 and errno == EINTR)
            {
            }

            if (WIFEXITED(status))
                result.code = WEXITSTATUS(status);
            else if (WIFSIGNALED(status))
                result.code = 128 + WTERMSIG(status);

            return result;
#endif
        }

        int start(const std::vector<std::string>& argv, const std::string& cwd)
        {
#ifdef _WIN32
            (void)argv;
            (void)cwd;
            return -1;
#else
            if (argv.empty())
                return -1;

            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
            if (not cwd.empty())
                posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());

            posix_spawnattr_t attributes;
            initAttributes(attributes, true);

            std::vector<std::string> args = argv;
            std::vector<char*> pointers = pointersTo(args);

            pid_t pid = 0;
            const int spawned = posix_spawnp(&pid, pointers[0], &actions, &attributes, pointers.data(), environ);

            posix_spawn_file_actions_destroy(&actions);
            posix_spawnattr_destroy(&attributes);

            return spawned == 0 ? static_cast<int>(pid) : -1;
#endif
        }

        void stop(int pid)
        {
#ifdef _WIN32
            (void)pid;
#else
            if (pid <= 0)
                return;

            if (kill(-pid, SIGTERM) != 0)
                kill(pid, SIGTERM);

            // The whole group gone, not only its leader: what it started dies with it. The leader
            // is reaped here, or by the thread running it (then waitpid here finds no child)
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
            while (std::chrono::steady_clock::now() < deadline)
            {
                waitpid(pid, nullptr, WNOHANG);
                if (not alive(pid))
                    return;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }

            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 and errno == EINTR)
            {
            }
#endif
        }
    }
}
