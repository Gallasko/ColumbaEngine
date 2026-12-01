#include "gtest/gtest.h"

#include "Compiler/counted_pool.h"
#include "Compiler/value_nanbox.h"

#include <cstdint>
#include <vector>

// CountedPool keeps each object's count in a header 8 bytes before it: a value that holds the
// object's address reaches its count in one read. These pin the slot layout, the free list and
// the order of the indices the debug output prints.

namespace pg
{
    namespace test
    {
        namespace
        {
            struct Probe
            {
                static int destroyed;

                explicit Probe(int value = 0) : value(value) {}
                ~Probe() { ++destroyed; }

                int value;
            };

            int Probe::destroyed = 0;
        }

        TEST(CountedPool, AllocateWritesACountOfOne)
        {
            CountedPool<Probe> pool;
            Probe* p = pool.allocate(7);

            const SlotHeader& header = CountedPool<Probe>::headerOf(p);

            EXPECT_EQ(header.count, 1u);
            EXPECT_EQ(header.held, 0u);
            EXPECT_EQ(header.interned, 0u);
            EXPECT_EQ(p->value, 7);

            pool.destroyAll();
        }

        TEST(CountedPool, HeaderSitsEightBytesBeforeTheObject)
        {
            CountedPool<Probe> pool;
            Probe* p = pool.allocate();

            EXPECT_EQ(reinterpret_cast<char*>(&CountedPool<Probe>::headerOf(p)) + 8, reinterpret_cast<char*>(p));

            pool.destroyAll();
        }

        TEST(CountedPool, ReleasedSlotIsReusedWithAFreshHeader)
        {
            CountedPool<Probe> pool;
            Probe* a = pool.allocate();

            SlotHeader& header = CountedPool<Probe>::headerOf(a);
            header.interned = 1;
            header.count = 5;

            pool.release(a);

            EXPECT_EQ(header.count, freeSlotCount);

            Probe* b = pool.allocate();

            EXPECT_EQ(b, a);
            EXPECT_EQ(header.count, 1u);
            EXPECT_EQ(header.held, 0u);
            EXPECT_EQ(header.interned, 0u);

            pool.destroyAll();
        }

        TEST(CountedPool, IndicesFollowAllocationOrderAcrossBlocks)
        {
            CountedPool<Probe> pool;
            std::vector<Probe*> p;

            for (int i = 0; i < 200; ++i)
                p.push_back(pool.allocate(i));

            for (size_t i : {0u, 63u, 64u, 127u, 128u, 199u})
            {
                EXPECT_EQ(pool.indexOf(p[i]), i);
                EXPECT_EQ(p[i]->value, static_cast<int>(i));
            }

            pool.destroyAll();
        }

        TEST(CountedPool, BlocksNeverMove)
        {
            CountedPool<Probe> pool;
            Probe* first = pool.allocate(42);

            for (int i = 0; i < 10000; ++i)
                pool.allocate(i);

            // Still the first slot of the first block, which a block moved would not be
            EXPECT_EQ(pool.indexOf(first), 0u);
            EXPECT_EQ(first->value, 42);

            pool.destroyAll();
        }

        TEST(CountedPool, AddressesFitThePayload)
        {
            CountedPool<Probe> pool;

            for (int i = 0; i < 1000; ++i)
                EXPECT_LE(reinterpret_cast<std::uintptr_t>(pool.allocate(i)), INDEX_MASK);

            pool.destroyAll();
        }

        TEST(CountedPool, DestroyAllRunsOnlyLiveDestructors)
        {
            CountedPool<Probe> pool;
            Probe* a = pool.allocate();
            pool.allocate();
            pool.allocate();

            Probe::destroyed = 0;

            pool.release(a);
            pool.destroyAll();

            EXPECT_EQ(Probe::destroyed, 3);
            EXPECT_EQ(pool.getNbElements(), 0u);
        }

        TEST(CountedPool, ForEachHeaderSeesFreeSlotsToo)
        {
            CountedPool<Probe> pool;
            Probe* a = pool.allocate();
            pool.allocate();
            pool.allocate();

            pool.release(a);

            int visited = 0;
            int free = 0;

            pool.forEachHeader([&](SlotHeader& header) {
                ++visited;

                if (header.count == freeSlotCount)
                    ++free;
            });

            EXPECT_EQ(visited, 3);
            EXPECT_EQ(free, 1);

            pool.destroyAll();
        }
    }
}
