#include "gtest/gtest.h"

#include "model/preview.h"

#include <cerrno>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace writer;

namespace
{
    // A socket listening on 127.0.0.1, on a port the system picks
    struct Listener
    {
        int fd = -1;
        int port = 0;

        Listener()
        {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            address.sin_port = 0;
            bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address));
            listen(fd, 4);
            socklen_t size = sizeof(address);
            getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size);
            port = ntohs(address.sin_port);
        }

        ~Listener() { close(); }

        void close()
        {
            if (fd >= 0)
                ::close(fd);
            fd = -1;
        }
    };

    double secondsSince(std::chrono::steady_clock::time_point start)
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    // Polls the launcher until a line holds `text` (or 5 s); all lines kept
    bool waitForLine(PreviewLauncher& launcher, const std::string& text, std::vector<std::string>& all)
    {
        const auto start = std::chrono::steady_clock::now();
        while (secondsSince(start) < 5.0)
        {
            for (auto& line : launcher.poll())
            {
                all.push_back(line);
                if (line.find(text) != std::string::npos)
                    return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return false;
    }
}

TEST(WriterPreview, SiteAnswers)
{
    Listener listener;
    EXPECT_TRUE(siteAnswers(listener.port, 500));
    const int port = listener.port;
    listener.close();
    EXPECT_FALSE(siteAnswers(port, 500));
}

TEST(WriterPreview, AServerThatNeverAnswersIsSaidAndStopped)
{
    Listener listener;
    const int port = listener.port;
    listener.close();

    auto launcher = std::make_unique<PreviewLauncher>("/tmp", port, std::vector<std::string>{"sh", "-c", "sleep 30"});
    launcher->setWaitMs(300);
    launcher->open("http://localhost:4321/preview/a-b/");

    std::vector<std::string> lines;
    EXPECT_TRUE(waitForLine(*launcher, "did not answer", lines));
    ASSERT_FALSE(lines.empty());
    EXPECT_NE(lines.front().find("starting the site"), std::string::npos) << lines.front();

    const int pid = launcher->serverPid();
    ASSERT_GT(pid, 0);
    launcher.reset();
    errno = 0;
    EXPECT_NE(kill(-pid, 0), 0);
    EXPECT_EQ(errno, ESRCH);
}

TEST(WriterPreview, OpensAtOnceWhenTheSiteAnswers)
{
    Listener listener;
    const auto file = std::filesystem::temp_directory_path() / "pg_writer_preview_opened";
    std::filesystem::remove(file);

    PreviewLauncher launcher("/tmp", listener.port, std::vector<std::string>{"sh", "-c", "sleep 30"},
                             std::vector<std::string>{"sh", "-c", "printf %s \"$1\" > " + file.string(), "sh"});
    const std::string url = "http://localhost:4321/preview/a-b/?draft=01-guide";
    launcher.open(url);

    std::vector<std::string> lines;
    EXPECT_TRUE(waitForLine(launcher, "opened", lines));
    EXPECT_EQ(launcher.serverPid(), 0);

    const auto start = std::chrono::steady_clock::now();
    std::string written;
    while (written != url and secondsSince(start) < 3.0)
    {
        std::ifstream in(file);
        std::stringstream text;
        text << in.rdbuf();
        written = text.str();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(written, url);
    std::filesystem::remove(file);
}
