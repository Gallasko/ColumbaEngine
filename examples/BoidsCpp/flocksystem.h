#pragma once

// The boids sample of columba (examples/Columba/samples/boids), written in C++ to compare the two:
// the same rules, the same constants, the same grid, the same entities and component writes.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "ECS/system.h"
#include "Systems/coresystems.h"
#include "Systems/windowrequests.h"
#include "Input/inputcomponent.h"
#include "2D/simple2dobject.h"
#include "UI/ttftext.h"

#ifdef __linux__
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif

namespace pg
{
    namespace boids
    {
        constexpr float RADIUS = 40.0f;
        constexpr float SEPARATION_RADIUS = 16.0f;
        constexpr float SEPARATION = 2400.0f;
        constexpr float ALIGNMENT = 1.0f;
        constexpr float COHESION = 0.8f;
        constexpr float MIN_SPEED = 60.0f;
        constexpr float MAX_SPEED = 160.0f;
        constexpr float SIZE = 6.0f;
        constexpr float PI = 3.14159265358979f;

        /** What the sample is asked to do: how many boids, and whether to run the bench */
        struct Options
        {
            int start = 2000;

            // --bench: a seeded flock stepped by a fixed 1/60 s, the mean time of steps 51..350 printed, then the window closes
            bool bench = false;
        };
    }

    // A boid's velocity, and the heading its colour was last set for
    struct Boid : public Component
    {
        DEFAULT_COMPONENT_MEMBERS(Boid)

        float vx = 0.0f;
        float vy = 0.0f;
        float heading = 0.0f;
    };

    struct BoidStats : public Component
    {
        DEFAULT_COMPONENT_MEMBERS(BoidStats)
    };

    // Named "Flock" as the script's system is, so a per-system timing reads the same name for both
    struct FlockSystem : public System<Own<Boid>, Own<BoidStats>, Listener<TickEvent>, Listener<OnMouseClick>, InitSys>
    {
        FlockSystem(WindowRequests* window, boids::Options options) : window(window), options(options), rng(options.bench ? 42u : std::random_device{}()) {}

        std::string getSystemName() const override { return "Flock"; }

        void init() override
        {
            registerGroup<Boid, PositionComponent, Simple2DObject>();

            const auto [width, height] = window->currentSize();

            spawn(options.start, width / 2.0f, height / 2.0f, 300.0f);

            auto stats = makeTTFText(ecsRef, 10, 10, 0, "default", "", 0.4f, {230.0f, 230.0f, 240.0f, 255.0f});
            ecsRef->attach<BoidStats>(stats.entity);
        }

        void onEvent(const OnMouseClick& event) override
        {
            if (options.bench)
                return;

            spawn(50, event.pos.x, event.pos.y, 20.0f);
        }

        // The ticks since the last step, as a script system's deltaTime is made
        void onEvent(const TickEvent& event) override
        {
            tickMs += event.tick;
        }

        void execute() override
        {
            if (tickMs <= 0.0f)
                return;

            const float deltaTime = tickMs / 1000.0f;
            tickMs = 0.0f;

            const auto start = std::chrono::steady_clock::now();

            step(options.bench ? 0.016f : deltaTime);

            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

            stepMs += ms;
            steps++;

            if (options.bench)
                benchStep(ms);

            // Every half second: the window's timings of the last second, and the mean step since the last line
            seconds += deltaTime;

            if (seconds >= 0.5f)
            {
                const auto t = window->timings();

                char line[256];
                std::snprintf(line, sizeof(line), "%zu boids (C++)   step %.2f ms   ECS pass %.1f ms (longest %.1f), %d a second   window %d new pictures of %d fps",
                    nbBoids, stepMs / steps, t.passMs, t.passMaxMs, static_cast<int>(t.passesPerSecond), static_cast<int>(t.picturesPerSecond), static_cast<int>(t.framesPerSecond));

                for (auto text : view<BoidStats>())
                {
                    if (auto ttf = ecsRef->getComponent<TTFText>(text->entityId))
                        ttf->setText(line);
                }

                seconds = 0.0f;
                stepMs = 0.0;
                steps = 0;
            }
        }

    private:
        static constant::Vector4D headingColour(float angle)
        {
            return {128.0f + 127.0f * std::cos(angle), 128.0f + 127.0f * std::cos(angle - 2.094f), 128.0f + 127.0f * std::cos(angle + 2.094f), 255.0f};
        }

        float randomRange(float low, float high)
        {
            return std::uniform_real_distribution<float>(low, high)(rng);
        }

        // n boids around (x, y), each with a random velocity
        void spawn(int n, float x, float y, float spread)
        {
            for (int i = 0; i < n; i++)
            {
                const float angle = randomRange(0.0f, 2.0f * boids::PI);
                const float speed = randomRange(boids::MIN_SPEED, boids::MAX_SPEED);

                auto entity = ecsRef->createEntity();

                auto pos = ecsRef->attach<PositionComponent>(entity);
                pos->setX(x + randomRange(-spread, spread));
                pos->setY(y + randomRange(-spread, spread));
                pos->setWidth(boids::SIZE);
                pos->setHeight(boids::SIZE);

                ecsRef->attach<ViewportComponent>(entity);
                ecsRef->attach<Simple2DObject>(entity, Shape2D::Square, headingColour(angle));

                auto boid = ecsRef->attach<Boid>(entity);
                boid->vx = speed * std::cos(angle);
                boid->vy = speed * std::sin(angle);
                boid->heading = angle;
            }
        }

        static int cellKey(int cx, int cy)
        {
            return cx * 10000 + cy;
        }

        // One frame of the flock: dt seconds
        void step(float dt)
        {
            const auto [w, h] = window->currentSize();
            const float width = static_cast<float>(w);
            const float height = static_cast<float>(h);

            // Read every boid once: its components, position and velocity
            positions.clear();
            moves.clear();
            shapes.clear();
            xs.clear();
            ys.clear();
            vxs.clear();
            vys.clear();
            cxs.clear();
            cys.clear();

            for (auto entity : viewGroup<Boid, PositionComponent, Simple2DObject>())
            {
                auto pos = entity->get<PositionComponent>();
                auto move = entity->get<Boid>();

                positions.push_back(pos);
                moves.push_back(move);
                shapes.push_back(entity->get<Simple2DObject>());
                xs.push_back(pos->x);
                ys.push_back(pos->y);
                vxs.push_back(move->vx);
                vys.push_back(move->vy);
            }

            const size_t n = xs.size();
            nbBoids = n;

            // The grid: each cell lists the boids in it
            for (auto& [key, cell] : grid)
                cell.clear();

            for (size_t i = 0; i < n; i++)
            {
                // Positions are wrapped into the window, never negative: the cast is the floor
                const int cx = static_cast<int>(xs[i] / boids::RADIUS);
                const int cy = static_cast<int>(ys[i] / boids::RADIUS);

                cxs.push_back(cx);
                cys.push_back(cy);

                grid[cellKey(cx, cy)].push_back(i);
            }

            const float radius2 = boids::RADIUS * boids::RADIUS;
            const float separation2 = boids::SEPARATION_RADIUS * boids::SEPARATION_RADIUS;

            for (size_t i = 0; i < n; i++)
            {
                const float x0 = xs[i];
                const float y0 = ys[i];
                float vx = vxs[i];
                float vy = vys[i];

                int count = 0;
                float meanVx = 0.0f, meanVy = 0.0f;
                float centreX = 0.0f, centreY = 0.0f;
                float awayX = 0.0f, awayY = 0.0f;

                for (int dx = -1; dx <= 1; dx++)
                {
                    for (int dy = -1; dy <= 1; dy++)
                    {
                        auto it = grid.find(cellKey(cxs[i] + dx, cys[i] + dy));

                        if (it == grid.end())
                            continue;

                        for (size_t j : it->second)
                        {
                            if (j == i)
                                continue;

                            const float ox = xs[j] - x0;
                            const float oy = ys[j] - y0;
                            const float d2 = ox * ox + oy * oy;

                            if (d2 < radius2)
                            {
                                count++;
                                meanVx += vxs[j];
                                meanVy += vys[j];
                                centreX += xs[j];
                                centreY += ys[j];

                                // Two boids at one place push nothing: there is no direction to push along
                                if (d2 < separation2 and d2 > 0.0001f)
                                {
                                    awayX -= ox / d2;
                                    awayY -= oy / d2;
                                }
                            }
                        }
                    }
                }

                if (count > 0)
                {
                    const float c = static_cast<float>(count);

                    const float ax = boids::ALIGNMENT * (meanVx / c - vx) + boids::COHESION * (centreX / c - x0) + boids::SEPARATION * awayX;
                    const float ay = boids::ALIGNMENT * (meanVy / c - vy) + boids::COHESION * (centreY / c - y0) + boids::SEPARATION * awayY;

                    vx += ax * dt;
                    vy += ay * dt;
                }

                // The speed stays between MIN_SPEED and MAX_SPEED
                const float speed = std::sqrt(vx * vx + vy * vy);

                if (speed > boids::MAX_SPEED)
                {
                    vx = vx * boids::MAX_SPEED / speed;
                    vy = vy * boids::MAX_SPEED / speed;
                }
                else if (speed < boids::MIN_SPEED and speed > 0.0001f)
                {
                    vx = vx * boids::MIN_SPEED / speed;
                    vy = vy * boids::MIN_SPEED / speed;
                }

                // Out of one edge, in at the other
                float x = x0 + vx * dt;
                float y = y0 + vy * dt;

                if (x < 0.0f) x += width;
                if (x >= width) x -= width;
                if (y < 0.0f) y += height;
                if (y >= height) y -= height;

                positions[i]->setX(x);
                positions[i]->setY(y);

                auto& move = moves[i];
                move->vx = vx;
                move->vy = vy;

                // The colour follows the heading, written only when it turned by more than 30 degrees
                const float angle = std::atan2(vy, vx);
                float turned = std::abs(angle - move->heading);

                if (turned > boids::PI)
                    turned = 2.0f * boids::PI - turned;

                if (turned > 0.52f)
                {
                    move->heading = angle;
                    shapes[i]->setColors(headingColour(angle));
                }
            }
        }

        // --bench: steps 51..350, as the script's bench measures them
        void benchStep(double ms)
        {
            benchSteps++;

            if (benchSteps > 50 and benchSteps <= 350)
                benchMs += ms;

            if (benchSteps == 350)
            {
                std::printf("BENCH C++ Flock step (steps 51..350): mean %.3f ms\n", benchMs / 300.0);
                std::fflush(stdout);

                SDL_Event close{};
                close.type = SDL_WINDOWEVENT;
                close.window.event = SDL_WINDOWEVENT_CLOSE;
                SDL_PushEvent(&close);
            }
        }

        WindowRequests* window;
        boids::Options options;
        std::mt19937 rng;

        // Kept from one step to the next so a step allocates nothing once warm
        std::vector<CompRef<PositionComponent>> positions;
        std::vector<CompRef<Boid>> moves;
        std::vector<CompRef<Simple2DObject>> shapes;
        std::vector<float> xs, ys, vxs, vys;
        std::vector<int> cxs, cys;
        std::unordered_map<int, std::vector<size_t>> grid;

        size_t nbBoids = 0;

        float tickMs = 0.0f;

        float seconds = 0.0f;
        double stepMs = 0.0;
        int steps = 0;

        int benchSteps = 0;
        double benchMs = 0.0;
    };
}
