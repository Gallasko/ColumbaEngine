#include "preview.h"

#include "Helpers/process.h"

#include <chrono>

#ifndef _WIN32
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace writer
{
    namespace
    {
#ifndef _WIN32
        bool connects(int family, int port, int timeoutMs)
        {
            const int fd = socket(family, SOCK_STREAM, 0);
            if (fd < 0)
                return false;
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);

            sockaddr_storage storage{};
            socklen_t size = 0;
            if (family == AF_INET)
            {
                auto* address = reinterpret_cast<sockaddr_in*>(&storage);
                address->sin_family = AF_INET;
                address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                address->sin_port = htons(static_cast<uint16_t>(port));
                size = sizeof(sockaddr_in);
            }
            else
            {
                auto* address = reinterpret_cast<sockaddr_in6*>(&storage);
                address->sin6_family = AF_INET6;
                address->sin6_addr = in6addr_loopback;
                address->sin6_port = htons(static_cast<uint16_t>(port));
                size = sizeof(sockaddr_in6);
            }

            bool ok = connect(fd, reinterpret_cast<sockaddr*>(&storage), size) == 0;
            if (not ok and errno == EINPROGRESS)
            {
                pollfd watched{fd, POLLOUT, 0};
                if (poll(&watched, 1, timeoutMs) == 1)
                {
                    int error = 0;
                    socklen_t length = sizeof(error);
                    getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length);
                    ok = error == 0;
                }
            }
            close(fd);
            return ok;
        }
#endif
    }

    // Both loopbacks: `astro dev` on "localhost" may listen on ::1 only
    bool siteAnswers(int port, int timeoutMs)
    {
#ifdef _WIN32
        (void)port;
        (void)timeoutMs;
        return false;
#else
        return connects(AF_INET, port, timeoutMs) or connects(AF_INET6, port, timeoutMs);
#endif
    }

    PreviewLauncher::PreviewLauncher(std::string siteDir, int port, std::vector<std::string> server, std::vector<std::string> opener)
        : siteDir(std::move(siteDir)), port(port), serverCommand(std::move(server)), opener(std::move(opener))
    {
    }

    PreviewLauncher::~PreviewLauncher()
    {
        closing = true;
        if (worker.joinable())
            worker.join();
        if (server.load() > 0)
            pg::process::stop(server.load());
    }

    void PreviewLauncher::open(const std::string& url)
    {
        if (opening.load())
        {
            say("the preview is on its way already");
            return;
        }
        if (worker.joinable())
            worker.join();
        opening = true;

        worker = std::thread([this, url]() {
            if (not siteAnswers(port, 300))
            {
                if (server.load() <= 0)
                {
                    std::string shown;
                    for (const auto& part : serverCommand)
                        shown += (shown.empty() ? "" : " ") + part;
                    say("starting the site (" + shown + ") in " + siteDir + "…");
                    server = pg::process::start(serverCommand, siteDir);
                    if (server.load() <= 0)
                    {
                        say("the site could not be started: " + shown);
                        opening = false;
                        return;
                    }
                }

                const auto start = std::chrono::steady_clock::now();
                bool answered = false;
                while (not closing.load() and std::chrono::steady_clock::now() - start < std::chrono::milliseconds(waitMs))
                {
                    if (siteAnswers(port, 200))
                    {
                        answered = true;
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                }
                if (closing.load())
                {
                    opening = false;
                    return;
                }
                if (not answered)
                {
                    say("the site did not answer in " + std::to_string(waitMs / 1000) + " s on port " + std::to_string(port));
                    opening = false;
                    return;
                }
                say("the site answers");
            }

            std::vector<std::string> argv = opener;
            argv.push_back(url);
            const int pid = pg::process::start(argv, "");
            if (pid > 0)
            {
                std::lock_guard<std::mutex> guard(lock);
                openers.push_back(pid);
            }
            say(pid > 0 ? "opened " + url : "could not open the browser on " + url);
            opening = false;
        });
    }

    std::vector<std::string> PreviewLauncher::poll()
    {
        std::lock_guard<std::mutex> guard(lock);
#ifndef _WIN32
        for (size_t i = 0; i < openers.size();)
        {
            if (waitpid(openers[i], nullptr, WNOHANG) != 0)
                openers.erase(openers.begin() + static_cast<long>(i));
            else
                ++i;
        }
#endif
        std::vector<std::string> taken;
        taken.swap(lines);
        return taken;
    }

    void PreviewLauncher::say(const std::string& line)
    {
        std::lock_guard<std::mutex> guard(lock);
        lines.push_back(line);
    }
}
