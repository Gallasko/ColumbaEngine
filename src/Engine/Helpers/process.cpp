#include "process.h"

#include <chrono>
#include <thread>

#ifdef _WIN32
// The handle list a child inherits (PROC_THREAD_ATTRIBUTE_HANDLE_LIST) is Vista's
#if not defined(_WIN32_WINNT) or _WIN32_WINNT < 0x0600
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cwchar>
#include <deque>
#include <map>
#include <mutex>
#else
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
#else
        namespace
        {
            // A program's words as Windows takes them: UTF-8, or the code page's bytes when they are not UTF-8
            std::wstring widen(const std::string& text)
            {
                if (text.empty())
                    return {};

                for (UINT page : {static_cast<UINT>(CP_UTF8), static_cast<UINT>(CP_ACP)})
                {
                    const DWORD flags = page == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
                    const int size = MultiByteToWideChar(page, flags, text.data(), static_cast<int>(text.size()), nullptr, 0);

                    if (size <= 0)
                        continue;

                    std::wstring wide(static_cast<size_t>(size), L'\0');
                    MultiByteToWideChar(page, flags, text.data(), static_cast<int>(text.size()), &wide[0], size);
                    return wide;
                }

                return {};
            }

            std::string systemMessage(DWORD code)
            {
                char* buffer = nullptr;
                const DWORD size = FormatMessageA(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                                  nullptr, code, 0, reinterpret_cast<char*>(&buffer), 0, nullptr);

                std::string text = size and buffer ? std::string(buffer, size) : "error " + std::to_string(code);
                LocalFree(buffer);

                while (not text.empty() and (text.back() == '\n' or text.back() == '\r' or text.back() == ' ' or text.back() == '.'))
                    text.pop_back();

                return text;
            }

            // One word of the command line, as the C runtime splits it back: quoted when it holds a space, a tab or a
            // quote, its quotes escaped and the backslashes before a quote (or the closing one) doubled
            void appendArgument(std::wstring& line, const std::wstring& arg)
            {
                if (not line.empty())
                    line += L' ';

                if (not arg.empty() and arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
                {
                    line += arg;
                    return;
                }

                line += L'"';

                for (size_t i = 0;; ++i)
                {
                    size_t backslashes = 0;

                    while (i < arg.size() and arg[i] == L'\\')
                    {
                        ++backslashes;
                        ++i;
                    }

                    if (i == arg.size())
                    {
                        line.append(backslashes * 2, L'\\');
                        break;
                    }

                    if (arg[i] == L'"')
                        line.append(backslashes * 2 + 1, L'\\');
                    else
                        line.append(backslashes, L'\\');

                    line += arg[i];
                }

                line += L'"';
            }

            // This environment with `changes` added or replacing a variable of the same name (names in any case):
            // the block CreateProcessW takes, each entry ended by a zero and the block by another
            std::wstring environmentWith(const std::vector<std::pair<std::string, std::string>>& changes)
            {
                std::vector<std::pair<std::wstring, std::wstring>> wideChanges;

                for (const auto& [name, value] : changes)
                    wideChanges.push_back({widen(name), widen(value)});

                auto sameName = [](const std::wstring& entry, const std::wstring& name) {
                    return entry.size() > name.size() and entry[name.size()] == L'='
                        and CompareStringOrdinal(entry.data(), static_cast<int>(name.size()), name.data(), static_cast<int>(name.size()), TRUE) == CSTR_EQUAL;
                };

                std::wstring block;
                wchar_t* strings = GetEnvironmentStringsW();

                for (const wchar_t* e = strings; e and *e; e += wcslen(e) + 1)
                {
                    const std::wstring entry = e;
                    bool replaced = false;

                    for (const auto& change : wideChanges)
                        if (sameName(entry, change.first))
                            replaced = true;

                    if (not replaced)
                        block += entry + L'\0';
                }

                if (strings)
                    FreeEnvironmentStringsW(strings);

                for (const auto& [name, value] : wideChanges)
                    block += name + L'=' + value + L'\0';

                block += L'\0';
                return block;
            }

            // Each child in a job of its own, so stop() ends what it started too: the jobs by pid until the run
            // ends or the child is stopped
            std::mutex jobsMutex;
            std::map<DWORD, HANDLE> jobs;

            void keepJob(DWORD pid, HANDLE job)
            {
                std::lock_guard<std::mutex> lock(jobsMutex);
                jobs[pid] = job;
            }

            void dropJob(DWORD pid)
            {
                std::lock_guard<std::mutex> lock(jobsMutex);
                auto it = jobs.find(pid);

                if (it != jobs.end())
                {
                    CloseHandle(it->second);
                    jobs.erase(it);
                }
            }

            struct Spawned
            {
                PROCESS_INFORMATION info = {};
                std::string error;   // "" when started
            };

            // A command line as CreateProcessW takes it, and the program it starts (for the messages)
            struct Command
            {
                std::wstring line;
                std::string program;
            };

            // argv's words, each quoted as the C runtime splits them back
            Command commandOf(const std::vector<std::string>& argv)
            {
                Command command{{}, argv.front()};

                for (const auto& arg : argv)
                    appendArgument(command.line, widen(arg));

                return command;
            }

            // The line for cmd.exe, as given: cmd does not split its line as the C runtime does, and /s takes the
            // outer quotes away whatever the line holds. /d: no AutoRun command of the registry before it
            Command shellCommandOf(const std::string& line)
            {
                const wchar_t* comspec = _wgetenv(L"COMSPEC");
                const std::wstring shell = comspec and *comspec ? comspec : L"cmd.exe";

                Command command{{}, "cmd.exe"};
                appendArgument(command.line, shell);
                command.line += L" /d /s /c \"" + widen(line) + L"\"";

                return command;
            }

            // The command started suspended with only `inherited` (stdin, stdout, stderr: one handle may be all three)
            // passed on, put in a job of its own, then resumed
            Spawned spawn(Command command, const std::string& cwd, const std::wstring* environment, HANDLE in, HANDLE out, HANDLE err,
                          bool ownGroup)
            {
                Spawned spawned;
                std::wstring& line = command.line;

                std::vector<HANDLE> inherited;
                for (HANDLE handle : {in, out, err})
                    if (std::find(inherited.begin(), inherited.end(), handle) == inherited.end())
                        inherited.push_back(handle);

                SIZE_T size = 0;
                InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
                std::vector<char> attributeBuffer(size);
                auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeBuffer.data());

                if (not InitializeProcThreadAttributeList(attributes, 1, 0, &size)
                    or not UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(), inherited.size() * sizeof(HANDLE),
                                                     nullptr, nullptr))
                {
                    spawned.error = "cannot start " + command.program + ": " + systemMessage(GetLastError());
                    return spawned;
                }

                STARTUPINFOEXW startup = {};
                startup.StartupInfo.cb = sizeof(startup);
                startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
                startup.StartupInfo.hStdInput = in;
                startup.StartupInfo.hStdOutput = out;
                startup.StartupInfo.hStdError = err;
                startup.lpAttributeList = attributes;

                const std::wstring wideCwd = widen(cwd);

                // No console window of its own: its output is ours to read
                DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED | CREATE_NO_WINDOW;
                if (ownGroup)
                    flags |= CREATE_NEW_PROCESS_GROUP;

                const BOOL started = CreateProcessW(nullptr, &line[0], nullptr, nullptr, TRUE, flags,
                                                    environment ? const_cast<wchar_t*>(environment->data()) : nullptr,
                                                    wideCwd.empty() ? nullptr : wideCwd.c_str(), &startup.StartupInfo, &spawned.info);
                const DWORD failure = GetLastError();

                DeleteProcThreadAttributeList(attributes);

                if (not started)
                {
                    spawned.error = "cannot start " + command.program + ": " + systemMessage(failure);
                    return spawned;
                }

                // A job can be refused (the parent's own job forbids it): the child still runs, stop() ends only it then
                HANDLE job = CreateJobObjectW(nullptr, nullptr);

                if (job and AssignProcessToJobObject(job, spawned.info.hProcess))
                    keepJob(spawned.info.dwProcessId, job);
                else if (job)
                    CloseHandle(job);

                ResumeThread(spawned.info.hThread);
                CloseHandle(spawned.info.hThread);
                spawned.info.hThread = nullptr;

                return spawned;
            }

            // A pipe whose end `childEnd` (0 read, 1 write) the child may inherit, the other end only ours
            bool openPipe(HANDLE ends[2], int childEnd)
            {
                SECURITY_ATTRIBUTES security = {sizeof(security), nullptr, TRUE};

                if (not CreatePipe(&ends[0], &ends[1], &security, 0))
                    return false;

                SetHandleInformation(ends[1 - childEnd], HANDLE_FLAG_INHERIT, 0);
                return true;
            }

            void closeEnd(HANDLE& handle)
            {
                if (handle)
                {
                    CloseHandle(handle);
                    handle = nullptr;
                }
            }

            // What the readers read, handed to the calling thread
            struct Chunks
            {
                std::mutex mutex;
                std::condition_variable ready;
                std::deque<std::pair<std::string, bool>> chunks;
                int open = 2;
            };

            void readAll(HANDLE handle, bool isErr, Chunks& chunks)
            {
                char buffer[65536];
                DWORD n = 0;

                while (ReadFile(handle, buffer, sizeof(buffer), &n, nullptr) and n > 0)
                {
                    std::lock_guard<std::mutex> lock(chunks.mutex);
                    chunks.chunks.push_back({std::string(buffer, n), isErr});
                    chunks.ready.notify_one();
                }

                std::lock_guard<std::mutex> lock(chunks.mutex);
                --chunks.open;
                chunks.ready.notify_one();
            }

            // A started command to its end: its input written, its outputs read, its code
            Result runCommand(const Command& command, const Options& options)
            {
                Result result;

                if (not options.cwd.empty())
                {
                    const DWORD attributes = GetFileAttributesW(widen(options.cwd).c_str());

                    if (attributes == INVALID_FILE_ATTRIBUTES or not (attributes & FILE_ATTRIBUTE_DIRECTORY))
                    {
                        result.code = 127;
                        result.err = "cannot run in '" + options.cwd + "': not a folder";
                        return result;
                    }
                }

                HANDLE in[2] = {}, out[2] = {}, err[2] = {};

                if (not openPipe(in, 0) or not openPipe(out, 1) or not openPipe(err, 1))
                {
                    const std::string reason = systemMessage(GetLastError());

                    for (HANDLE* ends : {in, out, err})
                    {
                        closeEnd(ends[0]);
                        closeEnd(ends[1]);
                    }

                    result.code = 127;
                    result.err = "cannot open pipes: " + reason;
                    return result;
                }

                std::wstring environment;
                if (not options.env.empty())
                    environment = environmentWith(options.env);

                auto spawned = spawn(command, options.cwd, options.env.empty() ? nullptr : &environment, in[0], out[1], err[1], options.ownGroup);

                // The child's ends are the child's: ours closed, its outputs end when it does
                closeEnd(in[0]);
                closeEnd(out[1]);
                closeEnd(err[1]);

                if (not spawned.error.empty())
                {
                    closeEnd(in[1]);
                    closeEnd(out[0]);
                    closeEnd(err[0]);
                    result.code = 127;
                    result.err = spawned.error;
                    return result;
                }

                const DWORD pid = spawned.info.dwProcessId;

                if (options.onStart)
                    options.onStart(static_cast<int>(pid));

                // Written and read together, each on a thread of its own: a large input and a large output would each
                // wait for the other. A command that stops reading ends the writing
                HANDLE inEnd = in[1];
                std::thread writer([inEnd, &options]() {
                    size_t written = 0;

                    while (written < options.input.size())
                    {
                        const size_t left = options.input.size() - written;
                        DWORD n = 0;

                        if (not WriteFile(inEnd, options.input.data() + written, static_cast<DWORD>(left < 65536 ? left : 65536), &n, nullptr))
                            break;

                        written += n;
                    }

                    CloseHandle(inEnd);
                });

                Chunks chunks;
                std::thread outReader(readAll, out[0], false, std::ref(chunks));
                std::thread errReader(readAll, err[0], true, std::ref(chunks));

                for (;;)
                {
                    std::unique_lock<std::mutex> lock(chunks.mutex);
                    chunks.ready.wait(lock, [&chunks]() { return not chunks.chunks.empty() or chunks.open == 0; });

                    if (chunks.chunks.empty())
                        break;

                    auto [chunk, isErr] = std::move(chunks.chunks.front());
                    chunks.chunks.pop_front();
                    lock.unlock();

                    (isErr ? result.err : result.out) += chunk;
                    if (options.onOutput)
                        options.onOutput(chunk, isErr);
                }

                outReader.join();
                errReader.join();
                closeEnd(out[0]);
                closeEnd(err[0]);

                WaitForSingleObject(spawned.info.hProcess, INFINITE);

                // A child that closed its outputs early and never read its input: the writer waits on a pipe no one
                // reads until the child is gone, which closes it
                writer.join();

                DWORD code = 0;
                GetExitCodeProcess(spawned.info.hProcess, &code);
                result.code = static_cast<int>(code);

                CloseHandle(spawned.info.hProcess);
                dropJob(pid);

                return result;
            }
        }
#endif

        Result run(const std::vector<std::string>& argv, const Options& options)
        {
            Result result;
#ifdef _WIN32
            if (argv.empty())
            {
                result.code = 127;
                result.err = "process::run: no program given";
                return result;
            }

            return runCommand(commandOf(argv), options);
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

        Result runShell(const std::string& line, const Options& options)
        {
#ifdef _WIN32
            return runCommand(shellCommandOf(line), options);
#else
            return run({"/bin/sh", "-c", line}, options);
#endif
        }

        int start(const std::vector<std::string>& argv, const std::string& cwd)
        {
#ifdef _WIN32
            if (argv.empty())
                return -1;

            SECURITY_ATTRIBUTES security = {sizeof(security), nullptr, TRUE};
            HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, OPEN_EXISTING, 0, nullptr);

            if (nul == INVALID_HANDLE_VALUE)
                return -1;

            auto spawned = spawn(commandOf(argv), cwd, nullptr, nul, nul, nul, true);
            CloseHandle(nul);

            if (not spawned.error.empty())
                return -1;

            CloseHandle(spawned.info.hProcess);
            return static_cast<int>(spawned.info.dwProcessId);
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
            if (pid <= 0)
                return;

            // No SIGTERM to ask first: its job ended at once, what it started with it, as SIGTERM's 128 + 15
            const DWORD terminated = 128 + 15;
            HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));

            {
                std::lock_guard<std::mutex> lock(jobsMutex);
                auto it = jobs.find(static_cast<DWORD>(pid));

                if (it != jobs.end())
                    TerminateJobObject(it->second, terminated);
                else if (process)
                    TerminateProcess(process, terminated);
            }

            if (process)
            {
                WaitForSingleObject(process, 3000);
                CloseHandle(process);
            }

            // A run's job is dropped when its run ends; a start's here
            dropJob(static_cast<DWORD>(pid));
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
