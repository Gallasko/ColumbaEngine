#pragma once

/**
 * @file counted_pool.h
 * @brief The pool of a refcounted VM type: each object's count sits in a header just before it
 *
 * A heap value holds its object's address (value_nanbox.h), so its count is one read at that
 * address minus 8, where a count kept in a vector of its own took the vector's start first. The
 * blocks never move: an address stays good for as long as its slot lives, as an index did.
 */

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <utility>
#include <vector>

#include "value_nanbox.h"

#include "logger.h"

namespace pg
{
    /** What a slot keeps before its object */
    struct SlotHeader
    {
        /** The refcount: an immortal one for a constant (VMPools::immortalCount), freeSlotCount on the free list */
        uint32_t count;

        /** A constant's count when it was frozen, which VM::cleanupFunction gives back */
        uint32_t held : 31;

        /** A string the intern map holds (VMPools::internedStrings) */
        uint32_t interned : 1;
    };

    static_assert(sizeof(SlotHeader) == 8, "the object follows its header at 8 bytes");

    /** The count of a slot on the free list: at or above every immortal count, so a retain or a release
     *  of a stale value that still names it leaves it as it is */
    inline constexpr uint32_t freeSlotCount = 0xFFFFFFFFu;

    template <typename T>
    class CountedPool
    {
        static_assert(alignof(T) <= 8, "an object sits 8 bytes after the start of its slot");

        struct Slot
        {
            SlotHeader header;

            union
            {
                alignas(T) unsigned char object[sizeof(T)];
                Slot* next;
            };
        };

        static constexpr size_t headerSize = sizeof(SlotHeader);

    public:
        CountedPool() = default;
        CountedPool(const CountedPool&) = delete;
        CountedPool& operator=(const CountedPool&) = delete;

        /** Frees the blocks: the objects still alive are destroyAll's */
        ~CountedPool()
        {
            for (Slot* block : blocks)
                delete[] block;
        }

        /** A new object, its count 1 */
        template <typename... Args>
        T* allocate(Args&&... args)
        {
            Slot* slot;

            if (freeList)
            {
                slot = freeList;
                freeList = slot->next;
            }
            else
            {
                if (highWater == size)
                    grow();

                slot = slotAt(highWater++);
            }

            T* object = ::new (static_cast<void*>(slot->object)) T(std::forward<Args>(args)...);

            slot->header.count = 1;
            slot->header.held = 0;
            slot->header.interned = 0;

            ++nbElements;

            return object;
        }

        /** Destroys the object and puts its slot on the free list, its count freeSlotCount */
        void release(T* object)
        {
            if (object == nullptr)
                return;

            object->~T();

            Slot* slot = slotOf(object);

            slot->header.count = freeSlotCount;
            slot->next = freeList;
            freeList = slot;

            --nbElements;
        }

        /** The header of an object of a CountedPool, whatever its type */
        static inline SlotHeader& headerOf(const void* object)
        {
            return *reinterpret_cast<SlotHeader*>(const_cast<char*>(static_cast<const char*>(object)) - headerSize);
        }

        /** The object's place in the pool, in the order the slots were first handed out: what the
         *  debug output prints, the same from run to run where an address is not */
        size_t indexOf(const T* object) const
        {
            const Slot* slot = slotOf(object);

            size_t first = 0;

            for (size_t block = 0; block < blocks.size(); ++block)
            {
                const size_t blockSize = sizeOfBlock(block);

                if (slot >= blocks[block] and slot < blocks[block] + blockSize)
                    return first + static_cast<size_t>(slot - blocks[block]);

                first += blockSize;
            }

            LOG_ERROR("Counted Pool", "Asked for the index of an object that is not of this pool");

            return 0;
        }

        /** The object at a place of the pool (indexOf's inverse) */
        T* at(size_t index) const
        {
            return reinterpret_cast<T*>(slotAt(index)->object);
        }

        /** Every slot ever handed out, live or free (freeSlotCount) */
        template <typename F>
        void forEachHeader(F&& f)
        {
            for (size_t index = 0; index < highWater; ++index)
                f(slotAt(index)->header);
        }

        /** Destroys every live object and empties the pool; the blocks stay */
        void destroyAll()
        {
            for (size_t index = 0; index < highWater; ++index)
            {
                Slot* slot = slotAt(index);

                if (slot->header.count != freeSlotCount)
                    reinterpret_cast<T*>(slot->object)->~T();
            }

            freeList = nullptr;
            highWater = 0;
            nbElements = 0;
        }

        /** Room for n objects without a new block */
        void reserve(size_t n)
        {
            while (size < n)
                grow();
        }

        /** The live objects */
        inline size_t getNbElements() const { return nbElements; }

        /** The slots of the blocks */
        inline size_t getSize() const { return size; }

    private:
        static inline Slot* slotOf(const T* object)
        {
            return reinterpret_cast<Slot*>(const_cast<char*>(reinterpret_cast<const char*>(object)) - headerSize);
        }

        /** Block 0 holds 64 slots, each block after it as many as all those before it */
        inline size_t sizeOfBlock(size_t block) const
        {
            return block == 0 ? 64 : size_t(64) << (block - 1);
        }

        inline Slot* slotAt(size_t index) const
        {
            if (index < 64)
                return &blocks[0][index];

            const size_t n = static_cast<size_t>(63 - __builtin_clzll(static_cast<unsigned long long>(index)));

            return &blocks[n - 5][index - (size_t(1) << n)];
        }

        void grow()
        {
            const size_t blockSize = sizeOfBlock(blocks.size());

            Slot* block = new Slot[blockSize];

            // A value keeps the address in its 47-bit payload: a block past it could not be named
            if (reinterpret_cast<std::uintptr_t>(block + blockSize) > INDEX_MASK)
            {
                LOG_ERROR("Counted Pool", "A block lies past the 47 bits a value holds an address in");
                std::abort();
            }

            blocks.push_back(block);
            size += blockSize;
        }

        std::vector<Slot*> blocks;
        Slot* freeList = nullptr;

        /** Slots handed out at least once: every slot below is live or on the free list */
        size_t highWater = 0;

        size_t size = 0;
        size_t nbElements = 0;
    };
}
