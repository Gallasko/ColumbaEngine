#pragma once

#include <string>

namespace pg
{
    /**
     * @brief Set the folder the engine's own files are read from:
     * res/logManager.pg, res/None.png, res/setupRenderer.pg, res/sysRegister.pg and shader/.
     *
     * Kept with exactly one trailing '/'. Empty (the default) reads them from the current directory.
     */
    void setEngineRoot(const std::string& root);

    /** @brief The engine root, "" or a folder ending in '/' */
    const std::string& engineRoot();

    /** @brief A path relative to the engine root */
    std::string enginePath(const std::string& relative);

    /**
     * @brief The first of exeDir and cwd holding res/logManager.pg, a shader/ folder and, when given,
     * the file `marker` (a host's own file, so another engine tree is not taken for its own),
     * absolute and ending in '/'; "" when neither does.
     */
    std::string findEngineRoot(const std::string& exeDir, const std::string& cwd, const std::string& marker = "");

    /** @brief The folder of the running binary, "" when it cannot be known */
    std::string executableDir();
}
