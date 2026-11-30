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
        AllocatorPool<std::string> stringPool;

        /** String interning map - maps string content to pool index for deduplication */
        std::unordered_map<std::string, uint32_t> internedStrings;

        /** Pool for closure objects */
        AllocatorPool<Closure> closurePool;

        /** Pool for function objects */
        AllocatorPool<ObjFunction> functionPool;

        /** Pool for upvalue objects */
        AllocatorPool<ObjUpvalue> upvaluePool;

        /** Pool for class objects */
        AllocatorPool<Klass> classPool;

        /** Pool for native function wrappers */
        AllocatorPool<NativeFunction> nativeFuncPool;

        /** Pool for instance objects */
        AllocatorPool<ObjInstance> instancePool;

        /** Pool for bound method objects */
        AllocatorPool<ObjBoundMethod> boundMethodPool;

        /** Pool for vector objects */
        AllocatorPool<ObjVector> vectorPool;

        /** Pool for custom pointer types (void*) */
        std::unordered_map<_unique_id, std::vector<void *>> customPointerPool;

        // ====================================================================
        // Reference Counts
        // ====================================================================

        // A refcounted value's tag is its pool (TAG_STRING .. TAG_VECTOR, value_nanbox.h): its count
        // is refCounts[GET_TAG(v)][GET_INDEX(v)], one load from the pools, where a table of member
        // pointers took two. Every heap value has its count, which VM::trackNewValue makes
        static_assert(TAG_STRING == 0 and TAG_CLOSURE == 1 and TAG_FUNCTION == 2 and TAG_UPVALUE == 3 and
                      TAG_CLASS == 4 and TAG_INSTANCE == 5 and TAG_BOUND_METHOD == 6 and TAG_VECTOR == 7,
                      "refCounts is indexed by the tags of the refcounted pools");

        /** Reference counts of the refcounted pools, by tag */
        std::vector<uint32_t> refCounts[8];

        /** Reference counts for native function pool */
        std::vector<uint32_t> nativeFuncRefCounts;

        /** A constant's count (freezeConstantIndices): retains and releases read its high bit and
         *  leave it as it is, which no other index lookup or test costs them */
        static constexpr uint32_t immortalCount = 0x80000000u;

        /** A count at or above this is a constant's */
        static constexpr uint32_t immortalFloor = 0x40000000u;

        /** What each frozen slot held when it was frozen, by tag: what VM::cleanupFunction gives back
         *  when the function whose constant it is goes */
        std::vector<uint32_t> frozenCounts[8];

        // ====================================================================
        // Max Constant Indices - values at or below these indices are constants
        // and should never be ref-counted or released
        // ====================================================================

        /** Max constant index for string pool (all indices <= this are constants) */
        uint32_t maxConstantStringIndex = UINT32_MAX;

        /** Max constant index for closure pool */
        uint32_t maxConstantClosureIndex = UINT32_MAX;

        /** Max constant index for function pool */
        uint32_t maxConstantFunctionIndex = UINT32_MAX;

        /** Max constant index for upvalue pool */
        uint32_t maxConstantUpvalueIndex = UINT32_MAX;

        /** Max constant index for class pool */
        uint32_t maxConstantClassIndex = UINT32_MAX;

        /** Max constant index for native function pool */
        uint32_t maxConstantNativeFuncIndex = UINT32_MAX;

        /** Max constant index for instance pool */
        uint32_t maxConstantInstanceIndex = UINT32_MAX;

        /** Max constant index for bound method pool */
        uint32_t maxConstantBoundMethodIndex = UINT32_MAX;

        /** Max constant index for vector pool */
        uint32_t maxConstantVectorIndex = UINT32_MAX;

        /** The count of a heap value (requiresRefCount) */
        inline uint32_t& countOf(Value v)
        {
            return refCounts[GET_TAG(v)][GET_INDEX(v)];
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

            // Reserve refcount vectors
            refCounts[TAG_STRING].reserve(stringCount);
            refCounts[TAG_CLOSURE].reserve(closureCount);
            refCounts[TAG_FUNCTION].reserve(functionCount);
            refCounts[TAG_UPVALUE].reserve(upvalueCount);
            refCounts[TAG_CLASS].reserve(classCount);
            nativeFuncRefCounts.reserve(functionCount);
            refCounts[TAG_INSTANCE].reserve(instanceCount);
            refCounts[TAG_BOUND_METHOD].reserve(instanceCount);
            refCounts[TAG_VECTOR].reserve(instanceCount);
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
            // Record the last allocated index for each pool as the max constant index
            // All indices <= max are constants and won't be ref-counted
            maxConstantStringIndex = stringPool.getNbElements() > 0 ? stringPool.getNbElements() - 1 : 0;
            maxConstantClosureIndex = closurePool.getNbElements() > 0 ? closurePool.getNbElements() - 1 : 0;
            maxConstantFunctionIndex = functionPool.getNbElements() > 0 ? functionPool.getNbElements() - 1 : 0;
            maxConstantUpvalueIndex = upvaluePool.getNbElements() > 0 ? upvaluePool.getNbElements() - 1 : 0;
            maxConstantClassIndex = classPool.getNbElements() > 0 ? classPool.getNbElements() - 1 : 0;
            maxConstantNativeFuncIndex = nativeFuncPool.getNbElements() > 0 ? nativeFuncPool.getNbElements() - 1 : 0;
            maxConstantInstanceIndex = instancePool.getNbElements() > 0 ? instancePool.getNbElements() - 1 : 0;
            maxConstantBoundMethodIndex = boundMethodPool.getNbElements() > 0 ? boundMethodPool.getNbElements() - 1 : 0;
            maxConstantVectorIndex = vectorPool.getNbElements() > 0 ? vectorPool.getNbElements() - 1 : 0;

            // Every slot holds a constant from now on, as every index up to the max did: what each held
            // is kept aside for cleanupFunction, the count itself becomes immortal. All of them, not
            // only those past the last freeze: a constant made since may have taken a slot freed below
            // it (a function cleaned up, then another prepared), and OP_Constant pushes a constant
            // without retaining it, so a counted one is freed at its first use. A free slot takes a
            // count of 1 again when it is reused (trackNewValue)
            for (uint8_t tag = 0; tag < 8; ++tag)
            {
                auto& counts = refCounts[tag];
                auto& held = frozenCounts[tag];

                held.resize(counts.size(), 0);

                for (size_t index = 0; index < counts.size(); ++index)
                {
                    if (counts[index] >= immortalFloor)
                        continue;

                    held[index] = counts[index];
                    counts[index] = immortalCount;
                }
            }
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
            const uint32_t index = GET_INDEX(v);
            auto& counts = refCounts[GET_TAG(v)];

            if (index >= counts.size() or counts[index] == 0)
                return false;

            if (counts[index] < immortalFloor)
                return --counts[index] == 0;

            uint32_t& held = frozenCounts[GET_TAG(v)][index];

            if (held == 0 or --held != 0)
                return false;

            counts[index] = 0;
            return true;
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
            {
                const auto& counts = refCounts[GET_TAG(v)];
                const uint32_t index = GET_INDEX(v);

                return index < counts.size() and counts[index] >= immortalFloor;
            }

            // Interned strings are ALWAYS constants (they live in VM's constantStrings vector)
            if (IS_INTERNED_STRING(v))
            {
                return true;
            }
            else if (IS_STRING(v))  // Long or small strings
            {
                // UINT32_MAX is sentinel value meaning "constants not frozen yet"
                if (maxConstantStringIndex == UINT32_MAX) return false;
                return AS_STRING_INDEX(v) <= maxConstantStringIndex;
            }
            else if (IS_CLOSURE(v))
            {
                if (maxConstantClosureIndex == UINT32_MAX) return false;
                return AS_CLOSURE_INDEX(v) <= maxConstantClosureIndex;
            }
            else if (IS_FUNC(v))
            {
                if (maxConstantFunctionIndex == UINT32_MAX) return false;
                return AS_FUNCTION_INDEX(v) <= maxConstantFunctionIndex;
            }
            else if (IS_UPVALUE(v))
            {
                if (maxConstantUpvalueIndex == UINT32_MAX) return false;
                return AS_UPVALUE_INDEX(v) <= maxConstantUpvalueIndex;
            }
            else if (IS_CLASS(v))
            {
                if (maxConstantClassIndex == UINT32_MAX) return false;
                return AS_CLASS_INDEX(v) <= maxConstantClassIndex;
            }
            else if (IS_NAT_FUNC(v))
            {
                if (maxConstantNativeFuncIndex == UINT32_MAX) return false;
                return AS_NATIVE_INDEX(v) <= maxConstantNativeFuncIndex;
            }
            else if (IS_INSTANCE(v))
            {
                if (maxConstantInstanceIndex == UINT32_MAX) return false;
                return AS_INSTANCE_INDEX(v) <= maxConstantInstanceIndex;
            }
            else if (IS_BOUND_METHOD(v))
            {
                if (maxConstantBoundMethodIndex == UINT32_MAX) return false;
                return AS_BOUND_METHOD_INDEX(v) <= maxConstantBoundMethodIndex;
            }
            else if (IS_VECTOR(v))
            {
                if (maxConstantVectorIndex == UINT32_MAX) return false;
                return AS_VECTOR_INDEX(v) <= maxConstantVectorIndex;
            }

            return false;
        }

        /**
         * @brief Get reference count vector by value tag
         *
         * @param v The value to get refcount vector for
         * @return Reference to the appropriate refcount vector
         */
        std::vector<uint32_t>& getRefCountVector(Value v)
        {
            // A refcounted value: its pool's refcounts, found by its tag
            if (IS_POS_TAGGED(v))
                return refCounts[GET_TAG(v)];

            // The other tags are not refcounted: only the string and native checks can hold here
            if (IS_STRING(v))
                return refCounts[TAG_STRING];

            if (IS_NAT_FUNC(v))
                return nativeFuncRefCounts;

            throw std::runtime_error("Invalid value type for refcount");
        }

        /**
         * @brief Ensure refcount vector is large enough for index
         *
         * @param v The value to check
         * @param index The index that needs to exist
         */
        inline void ensureRefCountCapacity(Value v, uint32_t index)
        {
            auto& counts = getRefCountVector(v);

            if (index >= counts.size())
            {
                counts.resize(index + 1, 0);
            }
        }

        // ====================================================================
        // Pool Object Access
        // ====================================================================

        /**
         * @brief Get string object from pool
         */
        inline std::string* getString(Value v)
        {
            return stringPool.getElement(AS_STRING_INDEX(v));
        }

        /**
         * @brief Get closure object from pool
         */
        inline Closure* getClosure(Value v)
        {
            return closurePool.getElement(AS_CLOSURE_INDEX(v));
        }

        /**
         * @brief Get function object from pool
         */
        inline ObjFunction* getFunction(Value v)
        {
            return functionPool.getElement(AS_FUNCTION_INDEX(v));
        }

        /**
         * @brief Get upvalue object from pool
         */
        inline ObjUpvalue* getUpvalue(Value v)
        {
            return upvaluePool.getElement(AS_UPVALUE_INDEX(v));
        }

        /**
         * @brief Get class object from pool
         */
        inline Klass* getClass(Value v)
        {
            return classPool.getElement(AS_CLASS_INDEX(v));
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
        inline ObjInstance* getInstance(Value v)
        {
            return instancePool.getElement(AS_INSTANCE_INDEX(v));
        }

        /**
         * @brief Get bound method object from pool
         */
        inline ObjBoundMethod* getBoundMethod(Value v)
        {
            return boundMethodPool.getElement(AS_BOUND_METHOD_INDEX(v));
        }

        /**
         * @brief Get vector object from pool
         */
        inline ObjVector* getVector(Value v)
        {
            return vectorPool.getElement(AS_VECTOR_INDEX(v));
        }

        inline void* getCustomPointer(Value v)
        {
            auto typeId = AS_CUSTOM_PTR_TYPE(v);

            const auto& pool = customPointerPool.at(typeId);

            return pool[AS_CUSTOM_PTR_INDEX(v)];
        }

        // ====================================================================
        // Generic Template Access (for advanced usage)
        // ====================================================================

        /**
         * @brief Template-based pool object access
         *
         * Usage: pools.getPoolObject<ElementType>(stringValue)
         */
        template<typename T>
        T* getPoolObject(Value v);

        /**
         * @brief Release object back to pool
         *
         * Called when refcount reaches zero
         */
        void releaseToPool(Value v)
        {
            if (IS_STRING(v))
            {
                stringPool.release(getString(v));
            }
            else if (IS_CLOSURE(v))
            {
                closurePool.release(getClosure(v));
            }
            else if (IS_FUNC(v))
            {
                functionPool.release(getFunction(v));
            }
            else if (IS_UPVALUE(v))
            {
                upvaluePool.release(getUpvalue(v));
            }
            else if (IS_CLASS(v))
            {
                classPool.release(getClass(v));
            }
            else if (IS_NAT_FUNC(v))
            {
                nativeFuncPool.release(getNativeFunc(v));
            }
            else if (IS_INSTANCE(v))
            {
                instancePool.release(getInstance(v));
            }
            else if (IS_BOUND_METHOD(v))
            {
                boundMethodPool.release(getBoundMethod(v));
            }
            else if (IS_VECTOR(v))
            {
                vectorPool.release(getVector(v));
            }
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

    // ====================================================================
    // Template Specializations
    // ====================================================================

    template<>
    inline std::string* VMPools::getPoolObject<std::string>(Value v)
    {
        return getString(v);
    }

    template<>
    inline Closure* VMPools::getPoolObject<Closure>(Value v)
    {
        return getClosure(v);
    }

    template<>
    inline ObjFunction* VMPools::getPoolObject<ObjFunction>(Value v)
    {
        return getFunction(v);
    }

    template<>
    inline ObjUpvalue* VMPools::getPoolObject<ObjUpvalue>(Value v)
    {
        return getUpvalue(v);
    }

    template<>
    inline Klass* VMPools::getPoolObject<Klass>(Value v)
    {
        return getClass(v);
    }

    template<>
    inline NativeFunction* VMPools::getPoolObject<NativeFunction>(Value v)
    {
        return getNativeFunc(v);
    }

    template<>
    inline ObjInstance* VMPools::getPoolObject<ObjInstance>(Value v)
    {
        return getInstance(v);
    }

    template<>
    inline ObjBoundMethod* VMPools::getPoolObject<ObjBoundMethod>(Value v)
    {
        return getBoundMethod(v);
    }

    template<>
    inline ObjVector* VMPools::getPoolObject<ObjVector>(Value v)
    {
        return getVector(v);
    }
}
