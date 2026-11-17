#pragma once

#include "painter.h"
#include "model/state.h"

#include <string>
#include <vector>

// What the Writer's screens share: the colours and small helpers
namespace writer::view
{
    const Colour Background{24.0f, 26.0f, 31.0f, 255.0f};
    const Colour Panel{30.0f, 33.0f, 40.0f, 255.0f};
    const Colour Bar{36.0f, 40.0f, 48.0f, 255.0f};
    const Colour Ink{222.0f, 225.0f, 230.0f, 255.0f};
    const Colour Dim{140.0f, 147.0f, 158.0f, 255.0f};
    const Colour Faint{96.0f, 102.0f, 112.0f, 255.0f};
    const Colour Green{46.0f, 160.0f, 67.0f, 255.0f};
    const Colour Amber{214.0f, 158.0f, 46.0f, 255.0f};
    const Colour AmberDark{74.0f, 56.0f, 18.0f, 255.0f};
    const Colour Blue{56.0f, 132.0f, 244.0f, 255.0f};
    const Colour Grey{62.0f, 67.0f, 77.0f, 255.0f};
    const Colour Red{240.0f, 96.0f, 88.0f, 255.0f};
    const Colour Selected{48.0f, 56.0f, 72.0f, 255.0f};

    inline std::string joined(const std::vector<std::string>& args)
    {
        std::string out;
        for (const auto& a : args)
            out += (out.empty() ? "" : " ") + (a.find(' ') != std::string::npos ? "\"" + a + "\"" : a);
        return out;
    }

    inline std::string lastLineOf(const std::string& output)
    {
        const std::string text = stripAnsi(output);
        size_t end = text.size();
        while (end > 0)
        {
            size_t start = text.rfind('\n', end - 1);
            start = start == std::string::npos ? 0 : start + 1;
            std::string line = text.substr(start, end - start);
            if (line.find_first_not_of(" \t\r") != std::string::npos and line.find("Runtime error occurred") == std::string::npos)
                return line;
            if (start == 0)
                break;
            end = start - 1;
        }
        return "";
    }

    inline int countMarkers(const std::string& text)
    {
        int count = 0;
        for (const char* marker : {"<!-- visual:", "<!-- number:"})
            for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + 1))
                ++count;
        return count;
    }

    inline bool inside(float x, float y, float rx, float ry, float rw, float rh)
    {
        return x >= rx and x < rx + rw and y >= ry and y < ry + rh;
    }
}
