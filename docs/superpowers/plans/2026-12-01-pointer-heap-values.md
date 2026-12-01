# Pointer Heap Values Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A refcounted PgScript value carries its object's address, and the object's count sits 8 bytes before it, so a retain or release is one memory read and reaching the object is none.

**Architecture:** The eight refcounted pools (TAG_STRING .. TAG_VECTOR) move from `AllocatorPool<T>` to a new `CountedPool<T>` whose slot is an 8-byte `SlotHeader` (count, frozen count, interned bit) followed by the object. Task 2 moves the counts into the headers while values still hold pool indices (one compiling, testable step). Task 3 then puts the object's address in the value's 47-bit payload: `getX(v)` becomes a mask and a cast, and `countOf(v)` becomes a load at `(v & INDEX_MASK) - 8`. Natives, interned strings, small strings and custom pointers keep their indices.

**Tech Stack:** C++17, GoogleTest (`test_compiler`), CMake build in `/release`.

**Spec:** the design agreed in conversation on 2026-12-01, summarized here:
- Payload: the object's address; x86-64 Linux user space and wasm32 fit in 47 bits. A block whose last slot lies past `INDEX_MASK` aborts at allocation, which also covers ARM64 (not shipped; would need `ptr >> 3`).
- Determinism is a hard requirement: tables only take int or string keys (`vm_struct_op.cpp:1070`), and nothing orders runtime values by their bits, so the order is unaffected. Debug output keeps printing a pool index, never an address.
- Pool blocks never move, so an address stays valid for the slot's life, as an index does now.

## Global Constraints

- Work on branch `Chronicle` in `/home/corse/Documents/PgEngine`; build in `/release` (`make -j4 test_compiler`, never a bare `-j`).
- Other sessions share the tree: `git add` named files only, no `git stash`, no whole-file rewrites of files you did not create.
- No `Co-Authored-By` line in commits. Commit subjects start with `PgScript: `.
- Comments follow the surrounding code: prose saying why, no "we".
- Known failures of `ctest -L compiler` before this work (not yours): AoC day 7, popping_jump 14/15, component_gen 05/10, yaml 07, DecodedPairs.AFieldWrittenAsAStatementWrites, FrontendDifferential; ProgramConstsPass only under `ctest -j`.
- `VMPools::immortalCount = 0x80000000u` and `immortalFloor = 0x40000000u` keep their values and meaning.

## Review Focus

1. **A script prepared, cleaned up and prepared again on one VM** (Chronicle re-runs scripts): new constants reuse freed slots and must come out immortal at the freeze, or OP_Constant frees them at first use. Test in Task 2.
2. **A stale value naming a freed slot** (a cache, a dangling upvalue): retain and release must leave the slot alone, not write into the free list. Test in Task 2.
3. **The same script in two VMs prints the same output**, including table and list iteration. Test in Task 3.
4. **Deleting a runtime long string whose text equals an interned constant** must not remove the constant from the intern map. Test in Task 2.
5. **The web build (wasm32)**: 32-bit addresses in the payload; build and smoke-run in Task 4.

---

### Task 1: `CountedPool<T>`

**Files:**
- Create: `src/Engine/Compiler/counted_pool.h`
- Create: `test/pgcompiler/unit/test_counted_pool.cc`
- Modify: `CMakeLists.txt:2082-2090` (add the test to `test_compiler`'s sources)

**Interfaces:**
- Produces, in `namespace pg`:
  - `struct SlotHeader { uint32_t count; uint32_t held : 31; uint32_t interned : 1; };` with `static_assert(sizeof(SlotHeader) == 8)`.
  - `constexpr uint32_t freeSlotCount = 0xFFFFFFFFu;` (the count of a slot on the free list; at or above every immortal count, so retain and release leave it as it is).
  - `template <typename T> class CountedPool` with:
    - `template <typename... Args> T* allocate(Args&&... args)`: header written as `{count 1, held 0, interned 0}`.
    - `void release(T* object)`: runs `~T`, sets the count to `freeSlotCount`, puts the slot on the free list.
    - `static SlotHeader& headerOf(const void* object)`: the header 8 bytes before the object.
    - `size_t indexOf(const T* object) const` and `T* at(size_t index) const`: the slot's place in the pool, 0-based in allocation order, and its inverse.
    - `template <typename F> void forEachHeader(F&& f)`: calls `f(SlotHeader&)` for every slot ever handed out, live or free.
    - `void destroyAll()`: runs `~T` on every live slot (count ≠ `freeSlotCount`) and empties the pool; the blocks stay.
    - `void reserve(size_t n)`, `size_t getNbElements() const` (live objects), `size_t getSize() const` (slots in the blocks).

- [ ] **Step 1: Write the failing tests** in `test_counted_pool.cc`, suite `CountedPool`, using a `Probe` type that counts its destructor runs in a static:
  - `AllocateWritesACountOfOne`: `headerOf(p).count == 1`, `held == 0`, `interned == 0`.
  - `HeaderSitsEightBytesBeforeTheObject`: `reinterpret_cast<char*>(&headerOf(p)) + 8 == reinterpret_cast<char*>(p)`.
  - `ReleasedSlotIsReusedWithAFreshHeader`: allocate `a`, set its `interned = 1` and `count = 5`, release `a`; `headerOf(a).count == freeSlotCount`; the next `allocate` returns `a` with header `{1, 0, 0}`.
  - `IndicesFollowAllocationOrderAcrossBlocks`: allocate 200; `indexOf(p[i]) == i` and `at(i) == p[i]` for i in {0, 63, 64, 127, 128, 199}.
  - `BlocksNeverMove`: the address of `p[0]` is unchanged after 10 000 more allocations.
  - `AddressesFitThePayload`: every address `<= INDEX_MASK`.
  - `DestroyAllRunsOnlyLiveDestructors`: allocate 3, release 1, `destroyAll()`; the probe counted 3 destructor runs in total (1 + 2) and `getNbElements() == 0`.
  - `ForEachHeaderSeesFreeSlotsToo`: allocate 3, release 1; `forEachHeader` visits 3 headers, one with `count == freeSlotCount`.

- [ ] **Step 2: Run them to verify they fail**
  Run: `cd /home/corse/Documents/PgEngine/release && make -j4 test_compiler`
  Expected: compile error, `counted_pool.h` not found.

- [ ] **Step 3: Implement `counted_pool.h`.** Slot: `struct alignas(8) Slot { SlotHeader header; union { aligned storage of T; Slot* next; }; }`, with `static_assert(alignof(T) <= 8)` and the object at offset 8. Block layout as `AllocatorPool` with N == 1 (block 0 holds 64 slots, block k holds 2^(k+5)), so `at` and `indexOf` use the same arithmetic as `memorypool.h:390` and its `keptIndex` inverse. When a block is made, if the address of its last slot is past `INDEX_MASK` (`value_nanbox.h`), `LOG_ERROR` and `std::abort()`. The destructor frees the blocks only, as `AllocatorPool` does.

- [ ] **Step 4: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='CountedPool.*'`
  Expected: 8 tests PASS.

- [ ] **Step 5: Commit**
  ```bash
  git add src/Engine/Compiler/counted_pool.h test/pgcompiler/unit/test_counted_pool.cc CMakeLists.txt
  git commit -m "PgScript: CountedPool, a pool whose slot keeps its object's count in a header"
  ```

---

### Task 2: The VM's pools and counts move into slot headers

Values still hold pool indices after this task; only where the count lives changes.

**Files:**
- Modify: `src/Engine/Compiler/vmpools.h` (pools, `countOf`, freeze, `releaseConstant`, `isConstant`, removals)
- Modify: `src/Engine/Compiler/vm.h:1310-1376` (`trackNewValue`), `vm.h:1325,1347` (debug prints)
- Modify: `src/Engine/Compiler/vm_helpers.cpp:260-345` (`deleteValue`), `:520-625` (`create*`)
- Modify: `src/Engine/Compiler/chunk.h:182-260` (`stringPool` type)
- Modify: `test/pgcompiler/unit/test_vm_memory.cc`, `test_vm_prepared.cc`, `test_none_value.cc`, `test_chunk_constants.cc`

**Interfaces:**
- Consumes: Task 1's `CountedPool<T>`, `SlotHeader`, `freeSlotCount`.
- Produces:
  - `VMPools::stringPool` … `vectorPool` (the 8 refcounted ones) are `CountedPool<T>`; `nativeFuncPool` stays `AllocatorPool<NativeFunction>`.
  - `uint32_t& VMPools::countOf(Value v)`: same signature, now the count in the slot header.
  - `size_t VMPools::indexOf(Value v) const`: the slot's place in its pool (for debug output).
  - `bool VMPools::frozen`: replaces every `maxConstant*Index` test of "frozen yet" (`maxConstantNativeFuncIndex` stays).
  - `std::unordered_map<std::string, std::string*> VMPools::internedStrings`.
  - Removed: `refCounts[8]`, `frozenCounts[8]`, the eight heap `maxConstant*Index` fields, `getRefCountVector`, `ensureRefCountCapacity`, `releaseToPool`, `getPoolObject` (nothing outside `vmpools.h` uses the last two).
  - `Chunk::stringPool` is `CountedPool<std::string>*`.

- [ ] **Step 1: Point the test helpers at the header.** The three `refCountOf`/`getRefCount` helpers (`test_vm_memory.cc:45`, `test_vm_prepared.cc:78`, `test_none_value.cc:29`) return `-1` when the value is not refcounted or its count is `freeSlotCount`, else `static_cast<int>(vm.pools.countOf(v))`. In `test_vm_memory.cc:321`, replace `maxConstantStringIndex = GET_INDEX(longStr)` with `vm->pools.freezeConstantIndices()`; drop the unused `index` at `:148`. In `test_chunk_constants.cc:49`, `longString` uses `vm.pools.stringPool.allocate(text)` and `indexOf` for the value.

- [ ] **Step 2: Write the failing tests** in `test_vm_memory.cc`, fixture `VMMemoryTest`:
  - `CountSitsInTheSlotHeader`: `v = vm->createVector()`; `&vm->pools.countOf(v) == &CountedPool<ObjVector>::headerOf(vm->asVector(v)).count`; after `retainValue(v)` the count is 2.
  - `StaleValueOfAFreedSlotIsLeftAlone`: `v = createVector()`, `releaseAndDelete(v)`; `countOf(v) == freeSlotCount`; `retainValue(v)` then `releaseValue(v)` returns false; the count is still `freeSlotCount`.
  - `FreezeKeepsTheCountInTheHeader`: a long string retained once (count 2); after `freezeConstantIndices()`, `countOf == immortalCount` and `isConstant` is true; `releaseConstant` returns false, then true; the count is then 0.
  - `DeletingARuntimeStringKeepsTheInternedOne`: `c = createString("an interned constant")`; freeze; `r = createString(std::string("an interned constant"))` (made after the freeze, not interned); `releaseAndDelete(r)`; `internedStrings.at("an interned constant") == vm->asStringPtr(c)`.

  In `test_vm_prepared.cc`, the test for Review Focus 1:
  - `PreparedAgainAfterCleanupKeepsItsConstants`: prepare and run a script with a long-string global, clean it up, then prepare and run a second script on the same VM that defines two long-string globals and prints them twice; it prints both texts both times, and the run ends OK. Use the file's existing prepare/run helpers.

- [ ] **Step 3: Run them to verify they fail**
  Run: `make -j4 test_compiler`
  Expected: build fails (`indexOf` is not a member of `AllocatorPool`, from `test_chunk_constants.cc`); the new tests can only fail or pass once Step 4 lands.

- [ ] **Step 4: Implement the pool switch**
  - `countOf(v)`: switch on `GET_TAG(v)` to the matching pool, `CountedPool<T>::headerOf(pool.at(GET_INDEX(v))).count`. Slow for now; Task 3 makes it one read.
  - `freezeConstantIndices()`: sets `frozen = true`, then for each of the 8 pools, `forEachHeader`: a count below `immortalFloor` moves into `held` and the count becomes `immortalCount`. Free slots (`freeSlotCount`) are skipped; they get a count of 1 when reused.
  - `releaseConstant(v)`: returns false for a count of 0 or `freeSlotCount`. A count below the floor is decremented, returning whether it reached 0. Otherwise `held` is decremented if it is not 0; when it reaches 0, the count is set to 0 and the function returns true.
  - `isConstant(v)`: heap values as now (count ≥ floor); interned strings true; natives through `maxConstantNativeFuncIndex`; any other value false.
  - `trackNewValue`: sets the header count to 1 (no resize).
  - `create*` (`vm_helpers.cpp:520-625`): `pool.allocate(...)`, the value from `pool.indexOf(ptr)`. `createString`'s intern path stores the pointer in `internedStrings` and sets `headerOf(ptr).interned = 1`; the "frozen yet" tests become `pools.frozen`.
  - `deleteValue`: `pool.release(ptr)` in place of `releaseAt`. A long string looks itself up in `internedStrings` only when its header says `interned`, and erases the entry only if the entry points at it.
  - `DEBUG_RUNTIME_MEMORY` prints use `pools.indexOf(v)`.
  - `chunk.h` keeps its index-based string reads, through `stringPool->at(...)`, until Task 3.

- [ ] **Step 5: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='VMMemoryTest.*:VMPrepared*:*none*:chunk_constants*:CountedPool.*'`
  Expected: all PASS.

- [ ] **Step 6: Run the compiler suite**
  Run: `ctest -L compiler` (serial)
  Expected: only the known failures in Global Constraints.

- [ ] **Step 7: Commit**
  ```bash
  git add src/Engine/Compiler/vmpools.h src/Engine/Compiler/vm.h src/Engine/Compiler/vm_helpers.cpp src/Engine/Compiler/chunk.h test/pgcompiler/unit/test_vm_memory.cc test/pgcompiler/unit/test_vm_prepared.cc test/pgcompiler/unit/test_none_value.cc test/pgcompiler/unit/test_chunk_constants.cc
  git commit -m "PgScript: a heap value's count lives in its pool slot's header"
  ```

---

### Task 3: A heap value carries its object's address

**Files:**
- Modify: `src/Engine/Compiler/value_nanbox.h:400-470` (`make*Value`), `:576-655` (`AS_*_INDEX`)
- Modify: `src/Engine/Compiler/vmpools.h` (`getX`, `countOf`, `indexOf`)
- Modify: `src/Engine/Compiler/vm_helpers.cpp` (`create*`), `src/Engine/Compiler/chunk.h:212-255`, `src/Engine/Compiler/decoded_chunk.h:60`, `src/Engine/Compiler/compiler_debug.cpp`
- Modify: `src/Engine/Compiler/counted_pool.h` (remove `at` and its test if nothing uses it any more)
- Test: `test/pgcompiler/unit/test_vm_memory.cc`, `test_vm_prepared.cc`, `test_none_value.cc:111`, `test_chunk_constants.cc`

**Interfaces:**
- Consumes: Task 2's `VMPools` (`countOf`, `indexOf`, `CountedPool` pools).
- Produces:
  - `makeStringValue(const std::string*)`, `makeClosureValue(const Closure*)`, `makeFunctionValue(const ObjFunction*)`, `makeUpvalueValue(const ObjUpvalue*)`, `makeClassValue(const Klass*)`, `makeInstanceValue(const ObjInstance*)`, `makeBoundMethodValue(const ObjBoundMethod*)`, `makeVectorValue(const ObjVector*)`: `POS_TAG_BASE | tag << TAG_SHIFT | address`.
  - `inline void* HEAP_PTR(Value v)`: `reinterpret_cast<void*>(v & INDEX_MASK)`.
  - Removed: `AS_STRING_INDEX`, `AS_CLOSURE_INDEX`, `AS_FUNCTION_INDEX`, `AS_UPVALUE_INDEX`, `AS_CLASS_INDEX`, `AS_INSTANCE_INDEX`, `AS_BOUND_METHOD_INDEX`, `AS_VECTOR_INDEX`. `GET_INDEX` stays for the negative tags.
  - `VMPools::getString(v)` … `getVector(v)` become static casts of `HEAP_PTR(v)`. `countOf(v)` is `reinterpret_cast<SlotHeader*>((v & INDEX_MASK) - 8)->count`, with no tag switch. `indexOf(v)` switches on the tag to `pool.indexOf(ptr)`.

- [ ] **Step 1: Write the failing tests**
  - `VMMemoryTest.HeapValueHoldsItsObjectAddress`: for a long string, a vector and a table, `(v & INDEX_MASK) == reinterpret_cast<uintptr_t>(vm->asStringPtr(v))` (and `asVector`, `asInstance` respectively).
  - `VMMemoryTest.CountIsOneReadFromTheValue`: `&vm->pools.countOf(v) == reinterpret_cast<uint32_t*>((v & INDEX_MASK) - 8)`.
  - `VMPrepared.SameScriptSameOutputInTwoVMs` (Review Focus 3): a script that fills a table with int and string keys in a scrambled order, plus a list of tables, then prints them with `for-in`; two fresh VMs give identical output.
  - Update `test_none_value.cc:111` to `makeStringValue(nullptr)`; `test_chunk_constants.cc`'s `longString` returns `makeStringValue(ptr)`.

- [ ] **Step 2: Run them to verify they fail**
  Run: `make -j4 test_compiler && ./test_compiler --gtest_filter='VMMemoryTest.HeapValue*:VMMemoryTest.CountIsOne*:VMPrepared.SameScript*'`
  Expected: the first two FAIL (the payload is an index); the third may already pass, and stays as a guard.

- [ ] **Step 3: Implement the switch**
  - `create*`: `make*Value(ptr)`.
  - `chunk.h` `valuesEqual`/`constantHash`: read long strings through `HEAP_PTR` when `stringPool` is set; the index bounds checks go.
  - `decoded_chunk.h:60`: `CallCache::callee = makeClosureValue(nullptr)` (no closure lives at 0).
  - `compiler_debug.cpp`: with a VM, `#` is followed by `vm->pools.indexOf(value)`; without one (disassembly), only the type is printed (`<func>`, `<string>` …). No address is ever printed.
  - The `ObjFunction::sharedClosure == 0` sentinel stays valid: no value has bits 0.

- [ ] **Step 4: Run the tests to verify they pass**
  Run: `make -j4 test_compiler && ./test_compiler`
  Expected: all PASS.

- [ ] **Step 5: Run the compiler and Chronicle suites**
  Run: `ctest -L compiler`, then `make -j4 test_chronicle && ./test_chronicle`
  Expected: only the known compiler failures; Chronicle all PASS.

- [ ] **Step 6: Commit**
  ```bash
  git add src/Engine/Compiler/value_nanbox.h src/Engine/Compiler/vmpools.h src/Engine/Compiler/vm_helpers.cpp src/Engine/Compiler/chunk.h src/Engine/Compiler/decoded_chunk.h src/Engine/Compiler/compiler_debug.cpp src/Engine/Compiler/counted_pool.h test/pgcompiler/unit/test_counted_pool.cc test/pgcompiler/unit/test_vm_memory.cc test/pgcompiler/unit/test_vm_prepared.cc test/pgcompiler/unit/test_none_value.cc test/pgcompiler/unit/test_chunk_constants.cc
  git commit -m "PgScript: a heap value holds its object's address, its count one read away"
  ```

---

### Task 4: Measure, and the web build

**Files:** none in the repo; scripts and binaries in the scratchpad.

- [ ] **Step 1: Same-session A/B.** Build the baseline from `git archive` of the commit before Task 1 into the scratchpad. Build `PgCompilerBootstrap` from HEAD, copy both binaries to the scratchpad (a parallel session may rebuild `/release`), then run them alternately, pinned to CPU 3 (`taskset -c 3`), best of 3×3, over the wren/clox suites (`--suite=wren,clox`) plus AoC day 4/7/8 and fib. Record cycles and instructions per scenario and the geomean.
  Expected: fewer instructions on every object-touching scenario; cycles judged against ±5% layout noise.

- [ ] **Step 2: Web build smoke run**
  Run: `cd /home/corse/Documents/PgEngine/em-nothreads && make ChronicleWeb`, then the headless playtest (Begin, a walk).
  Expected: builds; a life starts and a walk runs with no console error.

- [ ] **Step 3: Report** the A/B table and the web result to the user. No commit.
