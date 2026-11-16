#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The preview: the site's own dev server (astro dev, the only place /preview/<slug>/ exists),
// started when nothing answers, and the browser opened on the page
namespace writer
{
    // A TCP connect to 127.0.0.1:<port> succeeds within timeoutMs
    bool siteAnswers(int port, int timeoutMs);

    class PreviewLauncher
    {
    public:
        PreviewLauncher(std::string siteDir, int port = 4321,
                        std::vector<std::string> server = {"npm", "run", "dev"},
                        std::vector<std::string> opener = {"xdg-open"});

        // The server it started is stopped
        ~PreviewLauncher();

        PreviewLauncher(const PreviewLauncher&) = delete;
        PreviewLauncher& operator=(const PreviewLauncher&) = delete;

        // Returns at once; a worker starts the server when nothing answers, waits for it, opens url
        void open(const std::string& url);

        // Log lines since the last poll
        std::vector<std::string> poll();

        void setWaitMs(int ms) { waitMs = ms; }       // 60 s by default
        int serverPid() const { return server.load(); }

    private:
        void say(const std::string& line);

        std::string siteDir;
        int port;
        std::vector<std::string> serverCommand, opener;
        int waitMs = 60000;

        std::thread worker;
        std::atomic<bool> opening{false}, closing{false};
        std::atomic<int> server{0};

        std::mutex lock;
        std::vector<std::string> lines;
        std::vector<int> openers;      // reaped as they end
    };
}
