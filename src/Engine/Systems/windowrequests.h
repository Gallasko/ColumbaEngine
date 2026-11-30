#pragma once

#include <array>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace pg
{
    /**
     * @brief How the program kept up over the last second, for timings()
     *
     * The ECS runs its passes on its own threads and the window draws on the main thread: a frame shows
     * what the last finished pass made, so the window can draw more frames than there are new pictures.
     */
    struct FrameTimings
    {
        double framesPerSecond = 0.0;    // frames the window drew
        double picturesPerSecond = 0.0;  // of them, those that showed a new picture from the ECS
        double drawMs = 0.0;             // a frame's drawing calls, swap left out
        double passesPerSecond = 0.0;    // passes of the ECS
        double passMs = 0.0;             // a pass, from its start to its end
        double passMaxMs = 0.0;          // the longest pass
    };

    /**
     * @brief What scripts ask of the window: a title, a size, a clear colour
     *
     * Thread safe: a script sets a request from any thread (a hook runs on an ECS worker), and the
     * window takes it in its render loop, on the main thread, where SDL and GL calls belong.
     */
    struct WindowRequests
    {
        void setTitle(const std::string& title)
        {
            std::lock_guard<std::mutex> lock(mutex);
            pendingTitle = title;
        }

        void setSize(int width, int height)
        {
            std::lock_guard<std::mutex> lock(mutex);
            pendingSize = std::make_pair(width, height);
        }

        /** @brief In 0..255, kept as 0..1 for glClearColor */
        void setClearColor(float r, float g, float b)
        {
            std::lock_guard<std::mutex> lock(mutex);
            color = {r / 255.0f, g / 255.0f, b / 255.0f};
            colorChanged = true;
        }

        /** @brief The title asked for since the last take, if any */
        std::optional<std::string> takeTitle()
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto title = std::move(pendingTitle);
            pendingTitle.reset();
            return title;
        }

        /** @brief The size asked for since the last take, if any */
        std::optional<std::pair<int, int>> takeSize()
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto size = pendingSize;
            pendingSize.reset();
            return size;
        }

        /** @brief Whether the clear colour changed since the last take: the window draws again then */
        bool takeColorChange()
        {
            std::lock_guard<std::mutex> lock(mutex);
            bool changed = colorChanged;
            colorChanged = false;
            return changed;
        }

        /** @brief In 0..1, for glClearColor */
        std::array<float, 3> clearColor() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return color;
        }

        /** @brief The window tells its size after each resize */
        void setCurrentSize(int width, int height)
        {
            std::lock_guard<std::mutex> lock(mutex);
            current = std::make_pair(width, height);
        }

        std::pair<int, int> currentSize() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return current;
        }

        /** @brief The window tells the last second's timings, once a second */
        void setTimings(const FrameTimings& timings)
        {
            std::lock_guard<std::mutex> lock(mutex);
            lastTimings = timings;
        }

        FrameTimings timings() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            return lastTimings;
        }

    private:
        mutable std::mutex mutex;

        std::optional<std::string> pendingTitle;
        std::optional<std::pair<int, int>> pendingSize;

        std::array<float, 3> color = {0.0513f, 0.0501f, 0.123f};
        bool colorChanged = false;

        std::pair<int, int> current = {0, 0};

        FrameTimings lastTimings;
    };
}
