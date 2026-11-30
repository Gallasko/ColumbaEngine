#pragma once

// Times a loop's passes. Always compiled (not PROFILE-gated): a lock and two
// additions a pass.

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace pg
{
    /**
     * @brief How long a loop's passes took, gathered until someone takes them
     *
     * The loop records each pass's length; a reader (the window, once a second)
     * takes what was recorded since its last take. Thread safe.
     */
    class PassTimer
    {
    public:
        struct Totals
        {
            int64_t count = 0;
            int64_t totalUs = 0;
            int64_t maxUs = 0;
        };

        void record(int64_t us)
        {
            std::lock_guard<std::mutex> lock(mutex);

            totals.count++;
            totals.totalUs += us;
            totals.maxUs = std::max(totals.maxUs, us);
        }

        /** @brief The passes recorded since the last take, and start again from none */
        Totals take()
        {
            std::lock_guard<std::mutex> lock(mutex);

            Totals taken = totals;
            totals = Totals{};

            return taken;
        }

    private:
        std::mutex mutex;
        Totals totals;
    };
}
