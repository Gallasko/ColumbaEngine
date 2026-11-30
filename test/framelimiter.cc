#include "stdafx.h"

#include "gtest/gtest.h"

#include "Profiler/framelimiter.h"
#include "Profiler/passtimer.h"

#include "ECS/entitysystem.h"
#include "Systems/coresystems.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            using Limiter = BasicFrameLimiter<std::chrono::steady_clock>;
            using TimePoint = Limiter::TimePoint;
            using Us = std::chrono::microseconds;

            TimePoint at(int64_t us) { return TimePoint{Us{us}}; }
        }

        TEST(framelimiter_test, uncapped_is_noop)
        {
            Limiter limiter;

            EXPECT_EQ(limiter.getTargetFPS(), 0);

            EXPECT_EQ(limiter.nextDelay(at(0)).count(), 0);
            EXPECT_EQ(limiter.nextDelay(at(123456)).count(), 0);
        }

        TEST(framelimiter_test, paces_to_target_period)
        {
            Limiter limiter;
            limiter.setTargetFPS(100); // 10000 us period

            // First call arms the limiter without sleeping
            EXPECT_EQ(limiter.nextDelay(at(0)).count(), 0);

            // Frame body took 2ms: sleep the remaining 8ms
            EXPECT_EQ(limiter.nextDelay(at(2000)).count(), 8000);

            // Next deadline advanced by exactly one period (drift-free)
            EXPECT_EQ(limiter.nextDelay(at(12000)).count(), 8000);
        }

        TEST(framelimiter_test, slow_frame_gets_no_sleep)
        {
            Limiter limiter;
            limiter.setTargetFPS(100);

            EXPECT_EQ(limiter.nextDelay(at(0)).count(), 0);       // arms, next = 10000

            // Frame slightly over budget (12ms > 10ms, but < 2 periods): no sleep,
            // deadline still advances so the average rate recovers
            EXPECT_EQ(limiter.nextDelay(at(12000)).count(), 0);   // next = 20000
            EXPECT_EQ(limiter.nextDelay(at(14000)).count(), 6000);
        }

        TEST(framelimiter_test, resyncs_after_stall)
        {
            Limiter limiter;
            limiter.setTargetFPS(100);

            EXPECT_EQ(limiter.nextDelay(at(0)).count(), 0);       // next = 10000

            // Stalled way past the deadline (> one full period late): resync,
            // no sleep, and pacing resumes from the stall point
            EXPECT_EQ(limiter.nextDelay(at(50000)).count(), 0);   // next = 60000
            EXPECT_EQ(limiter.nextDelay(at(52000)).count(), 8000);
        }

        namespace
        {
            // Manually-advanced clock for the pass pacer tests. Deadlines are
            // kept in the past so pace() never actually sleeps.
            struct FakeClock
            {
                using duration = std::chrono::microseconds;
                using rep = duration::rep;
                using period = duration::period;
                using time_point = std::chrono::time_point<FakeClock, duration>;
                static constexpr bool is_steady = true;

                static int64_t nowUs;
                static time_point now() { return time_point{duration{nowUs}}; }
            };

            int64_t FakeClock::nowUs = 0;

            using Pacer = BasicFramePassPacer<FakeClock>;
        }

        TEST(framepasspacer_test, disabled_or_unmeasured_runs_free)
        {
            Pacer pacer;

            // No ratio, no frame signal: pace is a no-op
            FakeClock::nowUs = 1000;
            pacer.pace();
            EXPECT_EQ(pacer.passesScheduledThisFrame(), 0);

            // Ratio set but only one frame signal (no period measured yet)
            pacer.setPassesPerFrame(2);
            pacer.frameStarted();
            pacer.pace();
            EXPECT_EQ(pacer.measuredFramePeriodUs(), 0);
            EXPECT_EQ(pacer.passesScheduledThisFrame(), 0);
        }

        TEST(framepasspacer_test, budget_resets_on_new_frame)
        {
            Pacer pacer;
            pacer.setPassesPerFrame(2);

            FakeClock::nowUs = 1000;
            pacer.frameStarted();
            FakeClock::nowUs = 11000;
            pacer.frameStarted();                       // period = 10000 us
            EXPECT_EQ(pacer.measuredFramePeriodUs(), 10000);

            // Both pass deadlines (11000, 16000) are in the past at t=30000
            FakeClock::nowUs = 30000;
            pacer.pace();
            pacer.pace();
            EXPECT_EQ(pacer.passesScheduledThisFrame(), 2);
            EXPECT_EQ(pacer.scheduleBaseUs(), 11000);

            // New frame arrives: budget resets and reanchors to the new start
            FakeClock::nowUs = 31000;
            pacer.frameStarted();
            FakeClock::nowUs = 40000;
            pacer.pace();
            EXPECT_EQ(pacer.passesScheduledThisFrame(), 1);
            EXPECT_EQ(pacer.scheduleBaseUs(), 31000);
        }

        TEST(framepasspacer_test, stalled_renderer_advances_synthetically)
        {
            Pacer pacer;
            pacer.setPassesPerFrame(2);

            FakeClock::nowUs = 1000;
            pacer.frameStarted();
            FakeClock::nowUs = 11000;
            pacer.frameStarted();                       // period = 10000 us

            FakeClock::nowUs = 30000;
            pacer.pace();
            pacer.pace();                               // budget spent

            // No new frame and past the give-up point (11000 + 2*10000):
            // the schedule advances one synthetic period and keeps going
            FakeClock::nowUs = 31000;
            pacer.pace();
            EXPECT_EQ(pacer.scheduleBaseUs(), 21000);
            EXPECT_EQ(pacer.passesScheduledThisFrame(), 1);
        }

        TEST(framelimiter_test, runtime_retarget)
        {
            Limiter limiter;

            limiter.setTargetFPS(60);
            EXPECT_EQ(limiter.getTargetFPS(), 60);

            limiter.setTargetFPS(30);
            EXPECT_EQ(limiter.getTargetFPS(), 30);

            EXPECT_EQ(limiter.nextDelay(at(0)).count(), 0);        // arms, period 33333
            EXPECT_EQ(limiter.nextDelay(at(3333)).count(), 30000);

            // Disabling mid-run stops all pacing
            limiter.setTargetFPS(0);
            EXPECT_EQ(limiter.nextDelay(at(40000)).count(), 0);
            EXPECT_EQ(limiter.getTargetFPS(), 0);

            // Re-enabling re-arms from scratch
            limiter.setTargetFPS(100);
            EXPECT_EQ(limiter.nextDelay(at(100000)).count(), 0);
            EXPECT_EQ(limiter.nextDelay(at(102000)).count(), 8000);
        }

        TEST(passtimer_test, a_take_gives_the_passes_since_the_last)
        {
            PassTimer timer;

            timer.record(4000);
            timer.record(10000);
            timer.record(1000);

            auto totals = timer.take();

            EXPECT_EQ(totals.count, 3);
            EXPECT_EQ(totals.totalUs, 15000);
            EXPECT_EQ(totals.maxUs, 10000);

            // Taken: the next take starts from none
            timer.record(2000);

            totals = timer.take();

            EXPECT_EQ(totals.count, 1);
            EXPECT_EQ(totals.totalUs, 2000);
            EXPECT_EQ(totals.maxUs, 2000);

            totals = timer.take();

            EXPECT_EQ(totals.count, 0);
            EXPECT_EQ(totals.maxUs, 0);
        }

        TEST(passtimer_test, each_pass_of_the_ecs_is_timed)
        {
            EntitySystem ecs;

            ecs.executeOnce();
            ecs.executeOnce();

            EXPECT_EQ(ecs.passTimer.take().count, 2);
        }

        TEST(ticking_test, the_ticks_of_a_second_at_60_fps_add_up_to_it)
        {
            TickingSystem ticking(8);

            // A clock of the test's own, from 0
            ticking.advanceTo(0);

            int64_t ticks = 0;

            for (int frame = 1; frame <= 60; ++frame)
            {
                const auto due = ticking.advanceTo(frame * 1000 / 60);

                // 16 or 17 ms a frame: two ticks, three when the leftovers make one more
                EXPECT_TRUE(due == 2 or due == 3) << "frame " << frame << " got " << due;

                ticks += due;
            }

            EXPECT_EQ(ticks, 125);
        }

        TEST(ticking_test, time_short_of_a_tick_waits_for_the_next_pass)
        {
            TickingSystem ticking(8);

            ticking.advanceTo(0);

            EXPECT_EQ(ticking.advanceTo(5), 0);
            EXPECT_EQ(ticking.advanceTo(10), 1);   // 10 ms: one tick, 2 left
            EXPECT_EQ(ticking.advanceTo(16), 1);   // 6 + 2
            EXPECT_EQ(ticking.advanceTo(40), 3);   // 24
            EXPECT_EQ(ticking.advanceTo(41), 0);
        }

        TEST(ticking_test, a_clock_going_back_gives_no_tick)
        {
            TickingSystem ticking(8);

            ticking.advanceTo(100);

            EXPECT_EQ(ticking.advanceTo(50), 0);

            // Counted again from where the clock is now
            EXPECT_EQ(ticking.advanceTo(58), 1);
        }
    }
}
