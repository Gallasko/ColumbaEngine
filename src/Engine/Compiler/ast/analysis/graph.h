#pragma once

/**
 * @file graph.h
 * @brief Small algorithms the effects analysis shares: a sorted set in a vector, a pair of ids as one
 * key, and the strongly connected components of a graph (the call graph, the heap).
 */

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace pg
{
    namespace ast
    {
        namespace analysis
        {
            // Sorted, each item once
            template <typename T>
            void sortUnique(std::vector<T>& items)
            {
                std::sort(items.begin(), items.end());
                items.erase(std::unique(items.begin(), items.end()), items.end());
            }

            // Two ids as one key, `high` in the upper half
            constexpr uint64_t packPair(uint32_t high, uint32_t low)
            {
                return (static_cast<uint64_t>(high) << 32) | low;
            }

            // The strongly connected components of a graph, its nodes 0..n-1 and `successors[v]` the nodes
            // v has an edge to. A component comes after every component it reaches: callees before their
            // callers. Within a component, the nodes in the order Tarjan's stack gives them back. Tarjan's,
            // without recursion: a heap is thousands of objects deep
            inline std::vector<std::vector<uint32_t>> stronglyConnected(const std::vector<std::vector<uint32_t>>& successors)
            {
                constexpr uint32_t Unseen = std::numeric_limits<uint32_t>::max();

                const uint32_t n = static_cast<uint32_t>(successors.size());
                std::vector<uint32_t> index(n, Unseen), low(n, 0);
                std::vector<bool> onStack(n, false);
                std::vector<uint32_t> stack;
                std::vector<std::vector<uint32_t>> out;
                uint32_t counter = 0;

                // The depth-first walk: each frame is a node and its next edge
                std::vector<std::pair<uint32_t, size_t>> frames;

                auto enter = [&](uint32_t v) {
                    index[v] = low[v] = counter++;
                    stack.push_back(v);
                    onStack[v] = true;
                    frames.push_back({v, 0});
                };

                for (uint32_t root = 0; root < n; ++root)
                {
                    if (index[root] != Unseen)
                        continue;

                    enter(root);

                    while (not frames.empty())
                    {
                        const uint32_t v = frames.back().first;

                        if (frames.back().second < successors[v].size())
                        {
                            const uint32_t w = successors[v][frames.back().second++];

                            if (index[w] == Unseen)
                                enter(w);
                            else if (onStack[w])
                                low[v] = std::min(low[v], index[w]);

                            continue;
                        }

                        frames.pop_back();

                        if (not frames.empty())
                            low[frames.back().first] = std::min(low[frames.back().first], low[v]);

                        if (low[v] == index[v])
                        {
                            out.emplace_back();
                            uint32_t w;

                            do
                            {
                                w = stack.back();
                                stack.pop_back();
                                onStack[w] = false;
                                out.back().push_back(w);
                            } while (w != v);
                        }
                    }
                }

                return out;
            }
        }
    }
}
