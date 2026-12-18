#include "stdafx.h"

#include "runneroptions.h"

#include <cstdlib>
#include <filesystem>

namespace pg
{
    namespace
    {
        // The whole word as an int, false when it is not one
        bool readInt(const std::string& word, int& out)
        {
            if (word.empty())
                return false;

            char* end = nullptr;
            long value = std::strtol(word.c_str(), &end, 10);

            if (*end != '\0' or value <= 0)
                return false;

            out = static_cast<int>(value);
            return true;
        }

        // The whole word as a number of seconds, false when it is not one
        bool readSeconds(const std::string& word, double& out)
        {
            if (word.empty())
                return false;

            char* end = nullptr;
            double value = std::strtod(word.c_str(), &end);

            if (*end != '\0' or value < 0.0)
                return false;

            out = value;
            return true;
        }
    }

    bool parseRunnerOptions(int argc, char** argv, RunnerOptions& out, std::string& error)
    {
        out = RunnerOptions{};

        // The desktop options an export has no use for, as given
        bool quitAfterGiven = false;
        bool noWatchGiven = false;

        for (int i = 1; i < argc; ++i)
        {
            std::string word = argv[i];

            // The option's value, or an error naming the option when it is missing
            auto value = [&](std::string& into) {
                if (i + 1 >= argc)
                {
                    error = word + " needs a value";
                    return false;
                }

                into = argv[++i];
                return true;
            };

            std::string text;

            if (word == "--width" or word == "--height")
            {
                int& target = word == "--width" ? out.width : out.height;
                out.sizeGiven = true;

                if (not value(text))
                    return false;

                if (not readInt(text, target))
                {
                    error = word + " expects a positive whole number, not '" + text + "'";
                    return false;
                }
            }
            else if (word == "--quit-after")
            {
                if (not value(text))
                    return false;

                if (not readSeconds(text, out.quitAfter))
                {
                    error = word + " expects a number of seconds, not '" + text + "'";
                    return false;
                }

                quitAfterGiven = true;
            }
            else if (word == "--no-watch")
            {
                out.watch = false;
                noWatchGiven = true;
            }
            else if (word == "--export-web")
            {
                if (not value(out.exportWeb))
                    return false;
            }
            else if (word == "--export")
            {
                if (not value(out.exportDesktop))
                    return false;
            }
            else if (word == "--target")
            {
                if (not value(out.target))
                    return false;
            }
            else if (word == "--prebuilt")
                out.prebuilt = true;
            else if (word == "--temp")
            {
                if (not value(out.tempDir))
                    return false;
            }
            else if (word == "--no-threads")
                out.noThreads = true;
            else if (word == "--verbose")
                out.verbose = true;
            else if (word == "-O0")
                out.level = VmOptimizationLevel::O0;
            else if (word == "-O1")
                out.level = VmOptimizationLevel::O1;
            else if (word == "-O2")
                out.level = VmOptimizationLevel::O2;
            else if (word == "-O3")
                out.level = VmOptimizationLevel::O3;
            else if (word.size() > 1 and word[0] == '-')
            {
                error = "unknown option " + word;
                return false;
            }
            else
            {
                // The script, then what is after it is the program's own (options too, as they are)
                out.script = word;

                for (int j = i + 1; j < argc; ++j)
                    out.programArgs.push_back(argv[j]);

                break;
            }
        }

        // An export's own options mean nothing without one, and the run's mean nothing with one
        const bool web = not out.exportWeb.empty();
        const bool desktop = not out.exportDesktop.empty();
        const std::string flag = web ? "--export-web" : "--export";

        if (web and desktop)
            error = "--export and --export-web cannot be used together";
        else if (desktop and out.noThreads)
            error = "--no-threads is an option of --export-web";
        else if (not out.target.empty() and not desktop)
            error = "--target needs --export";
        else if (not out.target.empty() and out.target != "linux" and out.target != "windows")
            error = "--target is linux or windows";
        else if (not web and not desktop)
        {
            if (out.noThreads)
                error = "--no-threads needs --export-web";
            else if (out.prebuilt)
                error = "--prebuilt needs --export or --export-web";
            else if (not out.tempDir.empty())
                error = "--temp needs --export or --export-web";
            else if (out.verbose)
                error = "--verbose needs --export or --export-web";
        }
        else if (quitAfterGiven)
            error = "--quit-after is not an option of " + flag;
        else if (noWatchGiven)
            error = "--no-watch is not an option of " + flag;
        else if (not out.programArgs.empty())
            error = flag + " takes no program arguments: " + out.programArgs.front();

        if (not error.empty())
            return false;

        if (out.script.empty())
        {
            error = "no script given";
            return false;
        }

        return true;
    }

    bool resolveProgram(const std::string& given, std::string& mainPg, std::string& projectFile, std::string& error)
    {
        namespace fs = std::filesystem;

        std::error_code fsError;
        const fs::path path = fs::absolute(given, fsError).lexically_normal();

        mainPg.clear();
        projectFile.clear();

        fs::path folder;

        if (fs::is_directory(path, fsError))
        {
            folder = path;

            if (fs::is_regular_file(folder / "main.pg", fsError))
                mainPg = (folder / "main.pg").string();
        }
        else if (fs::is_regular_file(path, fsError))
        {
            folder = path.parent_path();
            mainPg = path.string();
        }
        else
        {
            error = "cannot open " + given;
            return false;
        }

        if (fs::is_regular_file(folder / "project.sz", fsError))
            projectFile = (folder / "project.sz").string();

        if (mainPg.empty() and projectFile.empty())
        {
            error = given + " has no main.pg or project.sz";
            return false;
        }

        return true;
    }

    std::string runnerUsage()
    {
        return "usage: columba [options] <main.pg | program folder> [program arguments]\n"
               "  --width W --height H   window size (default 1280x720)\n"
               "  -O0 -O1 -O2 -O3        script optimization level\n"
               "  --no-watch             do not reload scripts when they change (cannot be used with an export)\n"
               "  --export OUT           export the program as a desktop folder OUT, with its natives compiled to C++\n"
               "  --export-web OUT       export the program as a web page in the folder OUT, with its natives compiled to wasm\n"
               "  --target T             with --export: the system of the folder, linux or windows (default: this system)\n"
               "  --prebuilt             with --export or --export-web: use the prebuilt runner of runners/<target>, no C++ toolchain\n"
               "  --no-threads           with --export-web: build a page without threads, which works on any host and in any frame\n"
               "  --temp DIR             with --export or --export-web: keep the intermediate files in DIR\n"
               "  --verbose              with --export or --export-web: print each step with its duration and the command it ran\n"
               "  --quit-after S         close the window after S seconds (cannot be used with an export)\n"
               "Given a folder, columba runs the main.pg in it with the project.sz in it; either file may be missing, but not both. Given a .pg file, columba runs it with the project.sz in the same folder, if there is one.\n"
               "--export and --export-web cannot be used together, and an export takes no program arguments.\n";
    }
}
