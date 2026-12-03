#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "Compiler/value_nanbox.h"
#include "Compiler/chunk_serializer.h"
#include "Compiler/object.h"
#include "Helpers/algorithmmodule.h"

#include <sstream>

namespace pg {
namespace test {

class VMMemoryTest : public ::testing::Test
{
protected:
    VM* vm;
    ObjFunction* testFunction;
    Closure* testClosure;

    void SetUp() override
    {
        vm = new VM();

        // Create a test function and closure for interned string tests
        testFunction = new ObjFunction();
        testFunction->name = "<test>";
        testFunction->arity = 0;
        testClosure = new Closure(testFunction);

        // Set up a call frame pointing to this closure so asString() works
        vm->frames[0].closure = testClosure;
        vm->currentFrame = &vm->frames[0];
        vm->frameCount = 1;
    }

    void TearDown() override
    {
        delete testClosure;
        delete testFunction;
        delete vm;
        vm = nullptr;
    }

    // Helper to get refcount for a value
    int getRefCount(Value v)
    {
        if (not requiresRefCount(v))
            return -1; // Not ref-counted

        const uint32_t count = vm->pools.countOf(v);

        // A freed slot
        if (count == freeSlotCount)
            return -1;

        return static_cast<int>(count);
    }
};

// ===================================================================
// Basic Retain/Release Tests
// ===================================================================

TEST_F(VMMemoryTest, PrimitivesDontNeedRefCount)
{
    Value intVal = makeIntValue(42);
    Value boolVal = makeBoolValue(true);
    Value doubleVal = makeDoubleValue(3.14);

    EXPECT_FALSE(requiresRefCount(intVal));
    EXPECT_FALSE(requiresRefCount(boolVal));
    EXPECT_FALSE(requiresRefCount(doubleVal));
}

TEST_F(VMMemoryTest, SmallStringsDontNeedRefCount)
{
    // Small strings (≤5 chars) are stored inline
    Value smallStr = makeSmallStringValue("hello", 5);
    EXPECT_TRUE(IS_SMALL_STRING(smallStr));
    EXPECT_FALSE(requiresRefCount(smallStr));
}

TEST_F(VMMemoryTest, InternedStringsDontNeedRefCount)
{
    // Interned strings live in chunk's constantStrings vector
    testFunction->chunk.constantStrings.push_back("testString");
    Value internedStr = makeInternedStringValue(0);

    EXPECT_TRUE(IS_INTERNED_STRING(internedStr));
    EXPECT_FALSE(requiresRefCount(internedStr));
}

TEST_F(VMMemoryTest, LongStringsNeedRefCount)
{
    // Long strings (>5 chars) are heap-allocated
    Value longStr = vm->createString("this is a long string");

    EXPECT_TRUE(IS_STRING(longStr));
    EXPECT_FALSE(IS_SMALL_STRING(longStr));
    EXPECT_FALSE(IS_INTERNED_STRING(longStr));
    EXPECT_TRUE(requiresRefCount(longStr));
}

TEST_F(VMMemoryTest, NewStringHasRefCountOne)
{
    Value str = vm->createString("test string");

    int refCount = getRefCount(str);
    EXPECT_EQ(refCount, 1) << "Newly created string should have refcount=1";
}

TEST_F(VMMemoryTest, RetainIncrementsRefCount)
{
    Value str = vm->createString("test string");
    EXPECT_EQ(getRefCount(str), 1);

    vm->retainValue(str);
    EXPECT_EQ(getRefCount(str), 2);

    vm->retainValue(str);
    EXPECT_EQ(getRefCount(str), 3);
}

TEST_F(VMMemoryTest, ReleaseDecrementsRefCount)
{
    Value str = vm->createString("test string");
    vm->retainValue(str);
    vm->retainValue(str);
    EXPECT_EQ(getRefCount(str), 3);

    bool shouldDelete = vm->releaseValue(str);
    EXPECT_FALSE(shouldDelete);
    EXPECT_EQ(getRefCount(str), 2);

    shouldDelete = vm->releaseValue(str);
    EXPECT_FALSE(shouldDelete);
    EXPECT_EQ(getRefCount(str), 1);

    shouldDelete = vm->releaseValue(str);
    EXPECT_TRUE(shouldDelete) << "Release should return true when refcount reaches 0";
}

TEST_F(VMMemoryTest, ReleaseAndDeleteCleansUp)
{
    Value str = vm->createString("test string");

    EXPECT_EQ(getRefCount(str), 1);

    // Store the index before deletion
    auto& stringPool = vm->pools.stringPool;
    size_t poolSizeBefore = stringPool.getNbElements();

    vm->releaseAndDelete(str);

    // After deletion, the pool slot should be freed
    // Note: The pool might reuse the slot, but the refcount should be 0 or undefined
    int refCountAfter = getRefCount(str);
    EXPECT_TRUE(refCountAfter == 0 || refCountAfter == -1)
        << "After releaseAndDelete, refcount should be 0 or invalid";
}

// ===================================================================
// Interned String Tests
// ===================================================================

TEST_F(VMMemoryTest, InternedStringNotInPool)
{
    testFunction->chunk.constantStrings.push_back("myConstant");
    Value internedStr = makeInternedStringValue(0);

    EXPECT_TRUE(IS_INTERNED_STRING(internedStr));
    EXPECT_FALSE(requiresRefCount(internedStr));

    // Should be marked as constant
    EXPECT_TRUE(vm->pools.isConstant(internedStr));
}

TEST_F(VMMemoryTest, InternedStringNoRetain)
{
    testFunction->chunk.constantStrings.push_back("myConstant");
    Value internedStr = makeInternedStringValue(0);

    // Retain should be a no-op for interned strings
    Value retained = vm->retainValue(internedStr);
    EXPECT_EQ(retained, internedStr);

    // Release should also be a no-op
    bool shouldDelete = vm->releaseValue(internedStr);
    EXPECT_FALSE(shouldDelete);
}

TEST_F(VMMemoryTest, InternedStringCanBeUsedMultipleTimes)
{
    testFunction->chunk.constantStrings.push_back("sharedConstant");
    Value interned1 = makeInternedStringValue(0);
    Value interned2 = makeInternedStringValue(0);

    EXPECT_EQ(interned1, interned2);
    EXPECT_TRUE(IS_INTERNED_STRING(interned1));
    EXPECT_TRUE(IS_INTERNED_STRING(interned2));

    // Both can be used without affecting refcounts
    vm->retainValue(interned1);
    vm->retainValue(interned2);
    vm->releaseValue(interned1);
    vm->releaseValue(interned2);

    // No crashes, no memory issues
}

TEST_F(VMMemoryTest, AsStringWorksForInternedStrings) {
    testFunction->chunk.constantStrings.push_back("myInternedString");
    Value internedStr = makeInternedStringValue(0);

    std::string result = vm->asString(internedStr);
    EXPECT_EQ(result, "myInternedString");
}

// ===================================================================
// Chunk Constants Tests
// ===================================================================

TEST_F(VMMemoryTest, ChunkConstantsNotRefCounted) {
    // Create a chunk with a constant string
    Chunk chunk;
    Value str = vm->createString("constant in chunk");

    chunk.constants.push_back(str);

    // What exists when the VM freezes is a constant, as before it runs
    vm->pools.freezeConstantIndices();

    // Should be marked as constant
    EXPECT_TRUE(vm->pools.isConstant(str));

    // Retaining a constant should be a no-op
    vm->retainValue(str);
    // Release should also be a no-op for constants
    bool shouldDelete = vm->releaseValue(str);
    EXPECT_FALSE(shouldDelete);

    // OP_Constant pushes a constant without retaining it and its consumer releases it: a constant
    // released more often than retained is still not deleted
    EXPECT_FALSE(vm->releaseValue(str));
    EXPECT_FALSE(vm->releaseValue(str));
}

// ===================================================================
// Serialization Tests
// ===================================================================

TEST_F(VMMemoryTest, SerializeInternedString) {
    // Add interned string to chunk
    testFunction->chunk.constantStrings.push_back("internedConstant");
    Value internedStr = makeInternedStringValue(0);

    // Create a chunk with the interned string in constants
    Chunk chunk;
    chunk.constantStrings.push_back("internedConstant");
    chunk.constants.push_back(internedStr);

    // Serialize
    std::ostringstream out(std::ios::binary);
    bool success = ChunkSerializer::serialize(chunk, out, vm);
    EXPECT_TRUE(success);

    // Deserialize into a new VM with proper chunk context
    VM* vm2 = new VM();
    ObjFunction* testFunction2 = new ObjFunction();
    testFunction2->name = "<test2>";
    testFunction2->arity = 0;
    auto* testClosure2 = new Closure(testFunction2);

    Chunk chunk2;
    std::istringstream in(out.str(), std::ios::binary);
    success = ChunkSerializer::deserialize(chunk2, in, vm2);
    EXPECT_TRUE(success);

    // Set up frame so asString() works
    vm2->frames[0].closure = testClosure2;
    vm2->currentFrame = &vm2->frames[0];
    vm2->frameCount = 1;
    testFunction2->chunk = chunk2;

    // Check that constantStrings were transferred to chunk
    EXPECT_EQ(chunk2.constantStrings.size(), 1);
    EXPECT_EQ(chunk2.constantStrings[0], "internedConstant");

    // Check that the value was correctly deserialized
    EXPECT_EQ(chunk2.constants.size(), 1);
    Value deserializedStr = chunk2.constants[0];
    EXPECT_TRUE(IS_INTERNED_STRING(deserializedStr));
    EXPECT_EQ(AS_INTERNED_STRING_INDEX(deserializedStr), 0);

    // Verify we can read the string
    std::string result = vm2->asString(deserializedStr);
    EXPECT_EQ(result, "internedConstant");

    delete testClosure2;
    delete testFunction2;
    delete vm2;
}

TEST_F(VMMemoryTest, SerializeMixedStrings) {
    // Setup: interned string, long string, small string
    testFunction->chunk.constantStrings.push_back("interned");
    Value internedStr = makeInternedStringValue(0);
    Value longStr = vm->createString("this is a long heap string");
    Value smallStr = makeSmallStringValue("small", 5);

    Chunk chunk;
    chunk.constantStrings.push_back("interned");
    chunk.constants.push_back(internedStr);
    chunk.constants.push_back(longStr);
    chunk.constants.push_back(smallStr);

    // Mark the long string as a constant (in a real chunk it would be)
    vm->pools.freezeConstantIndices();

    // Serialize
    std::ostringstream out(std::ios::binary);
    bool success = ChunkSerializer::serialize(chunk, out, vm);
    EXPECT_TRUE(success);

    // Deserialize
    VM* vm2 = new VM();
    ObjFunction* testFunction2 = new ObjFunction();
    testFunction2->name = "<test2>";
    testFunction2->arity = 0;
    auto* testClosure2 = new Closure(testFunction2);

    Chunk chunk2;
    std::istringstream in(out.str(), std::ios::binary);
    success = ChunkSerializer::deserialize(chunk2, in, vm2);
    EXPECT_TRUE(success);

    // Set up frame so asString() works
    vm2->frames[0].closure = testClosure2;
    vm2->currentFrame = &vm2->frames[0];
    vm2->frameCount = 1;
    testFunction2->chunk = chunk2;

    EXPECT_EQ(chunk2.constants.size(), 3);

    // Verify each type
    Value v0 = chunk2.constants[0];
    EXPECT_TRUE(IS_INTERNED_STRING(v0));
    EXPECT_EQ(vm2->asString(v0), "interned");

    Value v1 = chunk2.constants[1];
    EXPECT_TRUE(IS_STRING(v1));
    EXPECT_EQ(vm2->asString(v1), "this is a long heap string");

    Value v2 = chunk2.constants[2];
    EXPECT_TRUE(IS_SMALL_STRING(v2));
    EXPECT_EQ(vm2->asString(v2), "small");

    delete testClosure2;
    delete testFunction2;
    delete vm2;
}

// ===================================================================
// Stress Tests
// ===================================================================

TEST_F(VMMemoryTest, MultipleInternedStringsNoLeaks) {
    // Create many interned strings
    for (int i = 0; i < 100; i++) {
        testFunction->chunk.constantStrings.push_back("string_" + std::to_string(i));
    }

    // Create values for all of them
    std::vector<Value> values;
    for (size_t i = 0; i < 100; i++) {
        values.push_back(makeInternedStringValue(i));
    }

    // Use them multiple times
    for (auto v : values) {
        EXPECT_TRUE(IS_INTERNED_STRING(v));
        vm->retainValue(v);
        vm->releaseValue(v);
        std::string str = vm->asString(v);
        EXPECT_FALSE(str.empty());
    }

    // No memory issues should occur in TearDown
}

TEST_F(VMMemoryTest, MixedStringOperationsNoLeaks) {
    // Mix of all string types
    testFunction->chunk.constantStrings.push_back("interned");
    Value interned = makeInternedStringValue(0);

    Value small = makeSmallStringValue("short", 5);
    Value long1 = vm->createString("long string 1");
    Value long2 = vm->createString("long string 2");

    // Simulate typical usage patterns
    vm->retainValue(long1);
    vm->retainValue(long2);

    // Copy values
    Value copy1 = long1;
    vm->retainValue(copy1);

    // Release in different order
    vm->releaseAndDelete(copy1);
    vm->releaseAndDelete(long1);
    vm->releaseAndDelete(long2);

    // Small and interned don't need cleanup
    EXPECT_FALSE(requiresRefCount(small));
    EXPECT_FALSE(requiresRefCount(interned));
}

// ===================================================================
// Counts in the slot headers (CountedPool)
// ===================================================================

TEST_F(VMMemoryTest, CountSitsInTheSlotHeader)
{
    Value v = vm->createVector();

    EXPECT_EQ(&vm->pools.countOf(v), &CountedPool<ObjVector>::headerOf(vm->asVector(v)).count);

    vm->retainValue(v);
    EXPECT_EQ(getRefCount(v), 2);

    vm->releaseValue(v);
    vm->releaseAndDelete(v);
}

// A value that still names a freed slot (a cache, a dangling upvalue) leaves the slot as it is:
// its count stays the free one, the free list stays whole
TEST_F(VMMemoryTest, StaleValueOfAFreedSlotIsLeftAlone)
{
    Value v = vm->createVector();
    vm->releaseAndDelete(v);

    EXPECT_EQ(vm->pools.countOf(v), freeSlotCount);

    vm->retainValue(v);
    EXPECT_FALSE(vm->releaseValue(v));

    EXPECT_EQ(vm->pools.countOf(v), freeSlotCount);
}

TEST_F(VMMemoryTest, FreezeKeepsTheCountInTheHeader)
{
    Value str = vm->createString("a long string made before the freeze");
    vm->retainValue(str);
    EXPECT_EQ(getRefCount(str), 2);

    vm->pools.freezeConstantIndices();

    EXPECT_EQ(vm->pools.countOf(str), VMPools::immortalCount);
    EXPECT_TRUE(vm->pools.isConstant(str));

    // What it held at the freeze comes back one release at a time
    EXPECT_FALSE(vm->pools.releaseConstant(str));
    EXPECT_TRUE(vm->pools.releaseConstant(str));
    EXPECT_EQ(vm->pools.countOf(str), 0u);

    vm->deleteValue(str);
}

// A string made while running is not interned: deleting one of the same text as a constant
// leaves the constant in the intern map
TEST_F(VMMemoryTest, DeletingARuntimeStringKeepsTheInternedOne)
{
    Value constant = vm->createString("an interned constant");

    vm->pools.freezeConstantIndices();

    Value runtime = vm->createString(std::string("an interned constant"));
    EXPECT_NE(vm->asStringPtr(runtime), vm->asStringPtr(constant));

    vm->releaseAndDelete(runtime);

    ASSERT_EQ(vm->pools.internedStrings.count("an interned constant"), 1u);
    EXPECT_EQ(vm->pools.internedStrings.at("an interned constant"), vm->asStringPtr(constant));
}

// ===================================================================
// A heap value holds its object's address
// ===================================================================

TEST_F(VMMemoryTest, HeapValueHoldsItsObjectAddress)
{
    Value str = vm->createString("a long string to find by address");
    Value vec = vm->createVector();
    Value table = vm->createTable();

    EXPECT_EQ(str & INDEX_MASK, reinterpret_cast<std::uintptr_t>(vm->asStringPtr(str)));
    EXPECT_EQ(vec & INDEX_MASK, reinterpret_cast<std::uintptr_t>(vm->asVector(vec)));
    EXPECT_EQ(table & INDEX_MASK, reinterpret_cast<std::uintptr_t>(vm->asInstance(table)));

    vm->releaseAndDelete(str);
    vm->releaseAndDelete(vec);
    vm->releaseAndDelete(table);
}

TEST_F(VMMemoryTest, CountIsOneReadFromTheValue)
{
    Value vec = vm->createVector();

    EXPECT_EQ(&vm->pools.countOf(vec), reinterpret_cast<uint32_t*>((vec & INDEX_MASK) - 8));

    vm->releaseAndDelete(vec);
}

TEST_F(VMMemoryTest, PopHandsOverTheListsReference)
{
    // The list held the entry once; popped, the result holds it instead, and nothing else does
    Value str = vm->createString("a string long enough to live on the heap");
    Value vec = vm->createVector();
    vm->asVector(vec)->fields.push_back(str);

    Value popped = AlgorithmModule::nativePop(vm, 1, &vec);

    EXPECT_EQ(popped, str);
    EXPECT_TRUE(vm->asVector(vec)->fields.empty());
    EXPECT_EQ(vm->pools.countOf(str), 1u);

    vm->releaseAndDelete(popped);
    vm->releaseAndDelete(vec);
}

} // namespace test
} // namespace pg
