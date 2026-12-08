#pragma once

#include <string>
#include <vector>

namespace pg
{
    /**
     * @brief How a web build tree compiles and links, as it recorded it for columba --export-web
     *
     * Written by CMake in each web tree (<tree>/export/columba_web_toolchain.sz): a desktop columba cannot
     * include another tree's header, so it reads this file at export time.
     */
    struct WebToolchain
    {
        /** @brief The web build folder */
        std::string tree;

        /** @brief em++ */
        std::string compiler;

        /** @brief The flags, -D and -I the tree compiles ColumbaWebRunner with */
        std::vector<std::string> compileFlags;

        /** @brief libColumbaWebRunner.a, libColumbaEngine.a */
        std::vector<std::string> linkInputs;

        std::vector<std::string> linkFlags;

        /** @brief "src@dst" pairs for --preload-file: the engine's files under /engine */
        std::vector<std::string> engineFiles;

        bool threads = true;

        inline static std::string getType() { return "WebToolchain"; }
    };

    /**
     * @brief Read <tree>/export/columba_web_toolchain.sz into `out`
     *
     * False and a one-line reason in `error` when it is missing (naming the file and "run make
     * ColumbaWebRunner in <tree>") or holds no toolchain.
     */
    bool readWebToolchain(const std::string& tree, WebToolchain& out, std::string& error);

    /**
     * @brief Read <tree>/export/<file> into `out`: a web tree's record or this tree's desktop one
     * (columba_desktop_toolchain.sz, written by make ColumbaDesktopRunner)
     *
     * False and a one-line reason in `error` naming the runner to make in `tree` when it is missing or incomplete.
     */
    bool readToolchainRecord(const std::string& tree, const std::string& file, WebToolchain& out, std::string& error);
}
