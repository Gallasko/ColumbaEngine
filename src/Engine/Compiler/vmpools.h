#pragma once

/**
 * @file vmpools.h
 * @brief Pool-based memory management for VM heap objects
 * @version 1.0
 *
 * This header provides segregated pool allocators for all VM heap types.
 * Each type has its own pool for better cache locality and reduced fragmentation.
 *
 * Benefits:
 * - O(1) allocation and deallocation
 * - Better cache locality (objects of same type are contiguous)
 * - Reduced heap fragmentation
 * - Fast reference counting using vector indices
 */

#include <vector>
#include <cstdint>
#include <stdexcept>
#include <unordered_map>
#include <string>

#include "value_nanbox.h"
#include "object.h"

#include "../Memory/memorypool.h"

#include "counted_pool.h"

#include "ECS/uniqueid.h"

namespace pg
{
    /**
     * @brief Pool manager for all VM heap objects
     *
     * Provides type-segregated pools for efficient allocation and deallocation.
     * Each pool type has its own AllocatorPool and reference count vector.
     */
    class VMPools
    {
    public:
        // ====================================================================
        // Type-Segregated Pools
        // ====================================================================

        /** Pool for string objects (ElementType) */
        CountedPool<std::string> stringPool;

        /** String interning map - maps string content to its pooled string for deduplication; the
         *  string's header says it is here (SlotHeader::interned) */
        std::unordered_map<std::string, std::string*> internedStrings;

        /** Pool for closure objects */
        CountedPool<Closure> closurePool;

        /** Pool for function objects */
        CountedPool<ObjFunction> functionPool;

        /** Pool for upvalue objects */
        CountedPool<ObjUpvalue> upvaluePool;

        /** Pool for class objects */
        CountedPool<Klass> classPool;

        /** Pool for native function wrappers */
        AllocatorPool<NativeFunction> nativeFuncPool;

        /** Pool for instance objects */
        CountedPool<ObjInstance> instancePool;

        /** Pool for bound method objects */
        CountedPool<ObjBoundMethod> boundMethodPool;

        /** Pool for vector objects */
        CountedPool<ObjVector> vectorPool;

        /** Pool for custom pointer types (void*) */
        std::unordered_map<_unique_id, std::vector<void *>> customPointerPool;

        // ====================================================================
        // Reference Counts
        // ====================================================================

        // A refcounted value's tag is its pool (TAG_STRING .. TAG_VECTOR, value_nanbox.h): its count is in
        // the header of its slot there (CountedPool)
        static_assert(TAG_STRING == 0 and TAG_CLOSURE == 1 and TAG_FUNCTION == 2 and TAG_UPVALUE == 3 and
                      TAG_CLASS == 4 and TAG_INSTANCE == 5 and TAG_BOUND_METHOD == 6 and TAG_VECTOR == 7,
                      "the tags of the refcounted pools");

        /** A constant's count (freezeConstantIndices): retains and releases read its high bit and
         *  leave it as it is, which no other index lookup or test costs them */
        static constexpr uint32_t immortalCount = 0x80000000u;

        /** A count at or above this is a constant's */
        static constexpr uint32_t immortalFloor = 0x40000000u;

        /** The constants are frozen (freezeConstantIndices): the VM runs */
        bool frozen = false;

        /** Max constant index for native function pool (all indices <= this are constants) */
        uint32_t maxConstantNativeFuncIndex = UINT32_MAX;

        /** The header of a heap value's slot (requiresRefCount): 8 bytes before its object */
        static inline SlotHeader& slotHeader(Value v)
        {
            return *reinterpret_cast<SlotHeader*>((v & INDEX_MASK) - sizeof(SlotHeader));
        }

        /** The count of a heap value (requiresRefCount): one read at the address the value holds */
        static inline uint32_t& countOf(Value v)
        {
            return slotHeader(v).count;
        }

        /** A heap value's place in its pool: what debug output prints, the same from run to run where
         *  an address is not */
        inline size_t indexOf(Value v) const
        {
            switch (GET_TAG(v))
            {
                case TAG_STRING:       return stringPool.indexOf(getString(v));
                case TAG_CLOSURE:      return closurePool.indexOf(getClosure(v));
                case TAG_FUNCTION:     return functionPool.indexOf(getFunction(v));
                case TAG_UPVALUE:      return upvaluePool.indexOf(getUpvalue(v));
                case TAG_CLASS:        return classPool.indexOf(getClass(v));
                case TAG_INSTANCE:     return instancePool.indexOf(getInstance(v));
                case TAG_BOUND_METHOD: return boundMethodPool.indexOf(getBoundMethod(v));
                default:               return vectorPool.indexOf(getVector(v));
            }
        }

        /** Calls f on each refcounted pool */
        template <typename F>
        void forEachCountedPool(F&& f)
        {
            f(stringPool);
            f(closurePool);
            f(functionPool);
            f(upvaluePool);
            f(classPool);
            f(instancePool);
            f(boundMethodPool);
            f(vectorPool);
        }

        // ====================================================================
        // Public API
        // ====================================================================

        /**
         * @brief Pre-allocate pools to expected sizes
         *
         * Call this during VM initialization to avoid runtime allocations
         *
         * @param stringCount Expected number of strings
         * @param closureCount Expected number of closures
         * @param functionCount Expected number of functions
         * @param upvalueCount Expected number of upvalues
         * @param classCount Expected number of classes
         * @param instanceCount Expected number of instances
         */
        void reserve(size_t stringCount = 1024,
                     size_t closureCount = 64,
                     size_t functionCount = 32,
                     size_t upvalueCount = 64,
                     size_t classCount = 16,
                     size_t instanceCount = 128)
        {
            // Reserve pool capacity
            stringPool.reserve(stringCount);
            closurePool.reserve(closureCount);
            functionPool.reserve(functionCount);
            upvaluePool.reserve(upvalueCount);
            classPool.reserve(classCount);
            nativeFuncPool.reserve(functionCount);
            instancePool.reserve(instanceCount);
            boundMethodPool.reserve(instanceCount);
            vectorPool.reserve(instanceCount);
        }

        /**
         * @brief Freeze current pool states as constant indices
         *
         * Call this after compilation but before VM execution.
         * All currently allocated pool indices are marked as constants
         * and will never be ref-counted or released.
         */
        void freezeConstantIndices()
        {
            frozen = true;

            maxConstantNativeFuncIndex = nativeFuncPool.getNbElements() > 0 ? nativeFuncPool.getNbElements() - 1 : 0;

            // Every slot holds a constant from now on: what each held is kept aside in its header for
            // cleanupFunction, the count itself becomes immortal. All of them, not only those made since
            // the last freeze: a constant made since may have taken a slot freed below them (a function
            // cleaned up, then another prepared), and OP_Constant pushes a constant without retaining
            // it, so a counted one is freed at its first use. A free slot (freeSlotCount) is passed by:
            // it takes a count of 1 when it is handed out again
            forEachCountedPool([](auto& pool) {
                pool.forEachHeader([](SlotHeader& header) {
                    if (header.count >= immortalFloor)
                        return;

                    header.held = header.count;
                    header.count = immortalCount;
                });
            });
        }

        /**
         * @brief Release one of a function's constants as the function goes (VM::cleanupFunction)
         *
         * A frozen constant gives back what it held when it was frozen; a value counted since (a
         * constant made after the freeze) gives back its own count.
         *
         * @return true when the value is to be deleted
         */
        bool releaseConstant(Value v)
        {
            SlotHeader& header = slotHeader(v);

            if (header.count == 0 or header.count == freeSlotCount)
                return false;

            if (header.count < immortalFloor)
                return --header.count == 0;

            if (header.held == 0 or --header.held != 0)
                return false;

            header.count = 0;
            return true;
        }

        /**
         * @brief Take a reference to a value that may be a constant, as releaseConstant gives one back
         *
         * A frozen constant counts it in what it holds, so that releaseConstant frees it with its last
         * holder; one that holds nothing is kept for good, and stays so. A counted value takes a count.
         */
        void retainConstant(Value v)
        {
            SlotHeader& header = slotHeader(v);

            if (header.count < immortalFloor)
                ++header.count;
            else if (header.count != freeSlotCount and header.held != 0)
                ++header.held;
        }

        /**
         * @brief Check if a value index is a constant (not runtime-allocated)
         *
         * @param v The value to check
         * @return true if the value is a constant and should not be ref-counted
         */
        inline bool isConstant(Value v) const
        {
            // A refcounted value: a constant holds an immortal count (freezeConstantIndices)
            if (IS_POS_TAGGED(v))
                return countOf(v) >= immortalFloor;

            // Interned strings are ALWAYS constants (they live in VM's constantStrings vector)
            if (IS_INTERNED_STRING(v))
                return true;

            if (IS_NAT_FUNC(v))
            {
                if (maxConstantNativeFuncIndex == UINT32_MAX) return false;
                return AS_NATIVE_INDEX(v) <= maxConstantNativeFuncIndex;
            }

            return false;
        }

        // ====================================================================
        // Pool Object Access
        // ====================================================================

        /**
         * @brief Get string object from pool
         */
        static inline std::string* getString(Value v)
        {
            return static_cast<std::string*>(HEAP_PTR(v));
        }

        /**
         * @brief Get closure object from pool
         */
        static inline Closure* getClosure(Value v)
        {
            return static_cast<Closure*>(HEAP_PTR(v));
        }

        /**
         * @brief Get function object from pool
         */
        static inline ObjFunction* getFunction(Value v)
        {
            return static_cast<ObjFunction*>(HEAP_PTR(v));
        }

        /**
         * @brief Get upvalue object from pool
         */
        static inline ObjUpvalue* getUpvalue(Value v)
        {
            return static_cast<ObjUpvalue*>(HEAP_PTR(v));
        }

        /**
         * @brief Get class object from pool
         */
        static inline Klass* getClass(Value v)
        {
            return static_cast<Klass*>(HEAP_PTR(v));
        }

        /**
         * @brief Get native function object from pool
         */
        inline NativeFunction* getNativeFunc(Value v)
        {
            return nativeFuncPool.getElement(AS_NATIVE_INDEX(v));
        }

        /**
         * @brief Get instance object from pool
         */
        static inline ObjInstance* getInstance(Value v)
        {
            return static_cast<ObjInstance*>(HEAP_PTR(v));
        }

        /**
         * @brief Get bound method object from pool
         */
        static inline ObjBoundMethod* getBoundMethod(Value v)
        {
            return static_cast<ObjBoundMethod*>(HEAP_PTR(v));
        }

        /**
         * @brief Get vector object from pool
         */
        static inline ObjVector* getVector(Value v)
        {
            return static_cast<ObjVector*>(HEAP_PTR(v));
        }

        inline void* getCustomPointer(Value v)
        {
            auto typeId = AS_CUSTOM_PTR_TYPE(v);

            const auto& pool = customPointerPool.at(typeId);

            return pool[AS_CUSTOM_PTR_INDEX(v)];
        }

        // ====================================================================
        // Statistics (for debugging and profiling)
        // ====================================================================

        /**
         * @brief Print pool statistics
         */
        void printStats() const
        {
            LOG_INFO("VMPools", "=== Pool Statistics ===");
            LOG_INFO("VMPools", "Strings:      " << stringPool.getNbElements() << " / " << stringPool.getSize());
            LOG_INFO("VMPools", "Closures:     " << closurePool.getNbElements() << " / " << closurePool.getSize());
            LOG_INFO("VMPools", "Functions:    " << functionPool.getNbElements() << " / " << functionPool.getSize());
            LOG_INFO("VMPools", "Upvalues:     " << upvaluePool.getNbElements() << " / " << upvaluePool.getSize());
            LOG_INFO("VMPools", "Classes:      " << classPool.getNbElements() << " / " << classPool.getSize());
            LOG_INFO("VMPools", "NativeFuncs:  " << nativeFuncPool.getNbElements() << " / " << nativeFuncPool.getSize());
            LOG_INFO("VMPools", "Instances:    " << instancePool.getNbElements() << " / " << instancePool.getSize());
            LOG_INFO("VMPools", "BoundMethods: " << boundMethodPool.getNbElements() << " / " << boundMethodPool.getSize());
            LOG_INFO("VMPools", "Vectors:      " << vectorPool.getNbElements() << " / " << vectorPool.getSize());
        }

    };
}
