# PgScript export Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `PgCompilerBootstrap --export <out> script.pg` writes a standalone Linux executable that holds the program as `.pgc` bytes and its `native fun`s as compiled C++.

**Architecture:** The CLI's run path moves into a small static library, `PgScriptHost`, which the CLI and every exported executable link. `--export` compiles the script as a `--typed-natives` compile does, runs `tools/gen_natives.pg` as a child of itself, writes a `payload.cpp` that embeds the `.pgc` and calls `pg::host::runExported`, then calls the C++ compiler recorded at configure time on `payload.cpp` + `natives.cpp`, linking `libPgScriptHost.a` and `libColumbaEngineMinimal.a`.

**Tech Stack:** C++17, CMake 3.22 (`file(GENERATE)`), GoogleTest (`test_compiler`), `pg::process::run` for child processes.

**Spec:** `/docs/superpowers/specs/2026-12-03-pgscript-export-design.md`

## Global Constraints

- Linux only. Nothing here is built for Emscripten; every new CMake line sits inside the existing `if(NOT ${CMAKE_SYSTEM_NAME} MATCHES "Emscripten")` blocks.
- Work and build in `/home/corse/Documents/PgEngine` on `Chronicle`, build tree `/release`. Build with plain `make <target>` from `/release`, never a bare `-j` (`-j4` at most when allowed to build).
- Other sessions edit this tree at the same time: commit only the files the task names (`git commit -- <paths>`), never `git add -A`, never stash.
- Commits carry no `Co-Authored-By` line.
- Engine style: 4-space indent, braces on their own line, `and` / `or` / `not`, sparse comments that say why.
- Only `PgCompilerBootstrap` exports. `PgCompiler` refuses `--export` and names `PgCompilerBootstrap`.
- An exported program prints what `PgCompilerBootstrap script.pg args…` prints, minus the banner line ("8 bytes per Value…") and log lines. `getArg(0)` is the executable, `getArg(1)` the script path as given to `--export`, `getArg(2)` onward the user's arguments.
- The exported executable exits 0 when the program ran, 1 on a runtime error or a failed startup. The CLI keeps exiting 0.
- A `native fun` the C++ writer can't handle is exported interpreted, and the export's last lines name it and the reason. A native in the payload's list that isn't registered stops the executable at startup, naming it.
- Exports link with `-pthread -static-libstdc++ -static-libgcc`, and compile with the tree's own `CMAKE_CXX_FLAGS` as they are.
- Intermediate files go in a temporary directory: deleted on success, kept and named on failure. Only `<out>` is written outside it.

## Review Focus

1. **A path with a space** (script and output in `…/with space/`) → the export works and `getArg(1)` prints the path as given. Test in Task 3 (`Export.PathsWithSpaces`).
2. **A script path holding `"` or `\`** → embedded in `payload.cpp` as a valid C++ literal. Test in Task 3 (`ExportPayload.EscapesTheScriptName`).
3. **Exporting twice to the same `<out>`** after editing the script → the second executable runs the edited program. Test in Task 3 (`Export.ReexportReplaces`).
4. **`--export` combined with `-c`, `-o` or `--typed-natives`** → refused with one line naming the conflict, nothing written. Test in Task 5 (`Export.RefusesOtherOutputs`).
5. **An `<out>` in a directory that doesn't exist** → the export fails, says so, and leaves no partial file. Test in Task 5 (`Export.MissingOutputDirFails`).

---

### Task 1: The VM records what became of each native fun

**Files:**
- Modify: `/src/Engine/Compiler/vm.h` (next to `typedNatives`, ~line 1400)
- Modify: `/src/Engine/Compiler/ast/pass/type_inference.cpp:519-532`
- Test: `/test/pgcompiler/unit/test_aot.cc`

**Interfaces:**
- Produces, in `vm.h`, namespace `pg`:
  ```cpp
  // What became of a native fun that typed clean (TypeInferencePass): compiled (hash set) or left
  // interpreted (hash empty, the reason and its line)
  struct NativeOutcome
  {
      std::string name;
      std::string hash;
      std::string reason;
      int line = 0;
  };
  ```
  and the member `std::vector<NativeOutcome> nativeOutcomes;` on `VM`, filled in the order the pass meets the natives, as `typedNatives` is.

- [ ] **Step 1: Write the failing test**

  In `test_aot.cc`, add `std::vector<NativeOutcome> outcomes;` to `Compiled` and `out.outcomes = vm.nativeOutcomes;` to `compile()`. Then:

  ```cpp
  TEST(TypedSz, OutcomesNameCompiledAndInterpreted)
  {
      // An import in a native fun's body has no typed AST form: it stays interpreted
      const Compiled c = compile(std::string(SumSquares) +
                                 "native fun g(x: int): int\n{\n    import \"math\"\n    return x + 1\n}\nprint(g(1))\n");
      ASSERT_EQ(c.result, InterpretResult::OK);
      ASSERT_EQ(c.outcomes.size(), 2u);

      EXPECT_EQ(c.outcomes[0].name, "sumSquares");
      EXPECT_EQ(c.outcomes[0].hash, hashIn(c.natives[0]));
      EXPECT_TRUE(c.outcomes[0].reason.empty());

      EXPECT_EQ(c.outcomes[1].name, "g");
      EXPECT_TRUE(c.outcomes[1].hash.empty());
      EXPECT_NE(c.outcomes[1].reason.find("has no typed AST form"), std::string::npos);
      EXPECT_EQ(c.outcomes[1].line, 16);  // the import's line
  }
  ```

- [ ] **Step 2: Run it to make sure it fails**

  Run: `cd /home/corse/Documents/PgEngine/release && make test_compiler && ./test_compiler --gtest_filter='TypedSz.Outcomes*'`
  Expected: build error, `NativeOutcome` / `nativeOutcomes` undeclared.

- [ ] **Step 3: Implement**

  Add the struct and member to `vm.h`. In `TypeInferencePass::runPass`, where a clean native gets its hash, push `{f->name.text, f->nativeHash, "", static_cast<int>(f->name.line)}`; in the `catch (const aot::Unwritable& e)` push `{f->name.text, "", e.what(), e.line}`. Natives refused with errors push nothing (the compile fails).

- [ ] **Step 4: Run the tests**

  Run: `./test_compiler --gtest_filter='TypedSz.*:AotSwap.*'`
  Expected: all pass. If the line asserted is not the import's, the outcome takes the line `Unwritable` names. Don't change the assertion to match some other line.

- [ ] **Step 5: Commit**

  ```bash
  git commit -m "PgScript: the VM records each native fun's outcome, compiled or interpreted and why" -- src/Engine/Compiler/vm.h src/Engine/Compiler/ast/pass/type_inference.cpp test/pgcompiler/unit/test_aot.cc
  ```

---

### Task 2: The script host library

**Files:**
- Create: `/src/Engine/Helpers/scripthost.h`, `/src/Engine/Helpers/scripthost.cpp`
- Modify: `/examples/PgCompiler/application.cpp` (`setLoggerSink`, `runFile`, `nativeLogInfo` moves out), `/examples/PgCompiler/application.h`
- Modify: `/CMakeLists.txt`: the new library after `ColumbaEngineMinimal` (~line 573); `PgCompilerBootstrap` (~580-595) and `PgCompiler` (~1744-1755) drop `osmodule.cpp` / `process.cpp` and link `PgScriptHost`; `test_compiler` (~2095) adds `src/Engine/Helpers/scripthost.cpp` and `test/pgcompiler/unit/test_script_host.cc`
- Test: `/test/pgcompiler/unit/test_script_host.cc`

**Interfaces:**
- Produces, in `scripthost.h`, namespace `pg::host`:
  ```cpp
  struct Options
  {
      VmOptimizationLevel level = VmOptimizationLevel::O3;
      bool profiling = false;
      std::vector<std::string> args;   // what getArg reads: [0] the binary, [1] the script, then the user's
  };

  // The terminal sink the CLI sets: info logs only when asked
  void setLogSink(bool showInfo);

  // The CLI's VM: the level on ecs, ecs.setupVm(vm), the os module, and the natives log, getArg, getArgCount
  // (getArg out of range gives "", as now). Profiling enabled when asked
  void setupVm(EntitySystem& ecs, VM& vm, const Options& options);

  // A compiled program held in memory (VM::interpretFromCachedBytecode, argCount 0)
  InterpretResult runBytecode(VM& vm, const std::vector<char>& bytecode, const std::string& scriptName);

  // vm.testOutput and the result's log line, as CompilerApp::runFile printed them; 0 when the program ran, 1 otherwise
  int report(VM& vm, InterpretResult result);
  ```
- CMake target `PgScriptHost` (STATIC): `scripthost.cpp`, `osmodule.cpp`, `process.cpp`. It takes the engine's include directories (`$<TARGET_PROPERTY:ColumbaEngineMinimal,INTERFACE_INCLUDE_DIRECTORIES>`) but links **no** engine library: each consumer links its own engine after it (`PgCompilerBootstrap`: `PgScriptHost ColumbaEngineMinimal`; `PgCompiler`: `PgScriptHost ColumbaEngine`), so the full and minimal engines never meet in one link.
- `test_compiler` and the other targets that compile `osmodule.cpp` themselves (`Columba`, the target at ~1652) don't change and don't link `PgScriptHost`.

- [ ] **Step 1: Write the failing tests** in `test_script_host.cc`

  ```cpp
  // Compiles source to a .pgc with the CLI (current_path()/"PgCompilerBootstrap" -c -o), returns its bytes
  std::vector<char> compiled(const std::string& source);

  TEST(ScriptHost, RunsBytecodeFromMemory)
  {
      const auto bytes = compiled("import \"string\"\n__dprint(toString(1 + 2 + 3))\n");
      EntitySystem ecs;
      VM vm;
      host::setupVm(ecs, vm, {});
      EXPECT_EQ(host::runBytecode(vm, bytes, "s.pg"), InterpretResult::OK);
      EXPECT_EQ(vm.testOutput, "6\n");
      EXPECT_EQ(host::report(vm, InterpretResult::OK), 0);
      EXPECT_EQ(host::report(vm, InterpretResult::RUNTIME_ERROR), 1);
  }

  TEST(ScriptHost, GetArgReadsTheGivenArgs)
  {
      const auto bytes = compiled("__dprint(getArg(2))\n__dprint(getArgCount())\n__dprint(getArg(9))\n");
      EntitySystem ecs;
      VM vm;
      host::Options options;
      options.args = {"bin", "s.pg", "hello"};
      host::setupVm(ecs, vm, options);
      ASSERT_EQ(host::runBytecode(vm, bytes, "s.pg"), InterpretResult::OK);
      EXPECT_EQ(vm.testOutput, "hello\n3\n\n");
  }

  TEST(ScriptHost, CliOutputUnchanged)
  {
      // A script run by the CLI with an argument: stdout as before the move
      // (process::run PgCompilerBootstrap s.pg abc, with s.pg = print(getArg(2)) / __dprint(1))
      EXPECT_EQ(run.code, 0);
      EXPECT_NE(run.out.find("abc"), std::string::npos);
      EXPECT_NE(run.out.find("1\n"), std::string::npos);
  }
  ```

- [ ] **Step 2: Run them to make sure they fail**

  Run: `make test_compiler`
  Expected: build error, `Helpers/scripthost.h` not found.

- [ ] **Step 3: Implement** `scripthost.cpp` by moving the code out of `CompilerApp` (the sink setup without the flag parsing, `nativeLogInfo`, the `setupVm` lines, the result switch). Then `CompilerApp::runFile` calls `host::setupVm(ecs, *vm, {optimizationLevel, profilingEnabled, args from m_argc/m_argv})` and ends with `host::report`. Its compile branch, `.pgc` branch and profiling prints stay where they are. `runREPL` uses `host::setupVm` too. The CMake changes are listed above.

- [ ] **Step 4: Run the tests**

  Run: `make PgCompilerBootstrap PgCompiler test_compiler && ./test_compiler --gtest_filter='ScriptHost.*:TypedSz.*'`
  Expected: all pass. Then `./PgCompilerBootstrap ../test/pgcompiler/examples/adventofcode2026/day2/part2.pg` prints the same totals as before the change.

- [ ] **Step 5: Commit**

  ```bash
  git commit -m "PgScript: the CLI's run path is a library, PgScriptHost, for the CLIs and exported programs" -- src/Engine/Helpers/scripthost.h src/Engine/Helpers/scripthost.cpp examples/PgCompiler/application.cpp examples/PgCompiler/application.h CMakeLists.txt test/pgcompiler/unit/test_script_host.cc
  ```
  `CMakeLists.txt` may hold another session's uncommitted edits. Before committing, check `git diff CMakeLists.txt` shows only this task's hunks. If it shows more, stage only this task's hunks with `git add -p CMakeLists.txt`, then `git commit` without the path list.

---

### Task 3: `--export` for a script without natives

**Files:**
- Create: `/examples/PgCompiler/export.h`, `/examples/PgCompiler/export.cpp`
- Modify: `/src/Engine/Helpers/scripthost.h/.cpp` (adds `runExported`)
- Modify: `/examples/PgCompiler/main.cpp` (skip `--export`'s operand when finding the script; help line), `/examples/PgCompiler/application.cpp/.h` (`exportFile` member, parsed in `setLoggerSink` with the other flags)
- Modify: `/CMakeLists.txt`: `file(GENERATE)` of the toolchain header; `export.cpp` and `${CMAKE_BINARY_DIR}/export` include dir on `PgCompilerBootstrap` only
- Test: `/test/pgcompiler/unit/test_export.cc` (added to `test_compiler`)

**Interfaces:**
- Consumes: `host::setupVm`, `host::runBytecode`, `host::report`, `host::setLogSink` (Task 2); `VM::nativeOutcomes` (Task 1).
- Produces, in `scripthost.h`:
  ```cpp
  struct ExportedProgram
  {
      const unsigned char* bytecode;
      size_t size;
      const char* script;            // the path given to --export: getArg(1)
      int level;                     // a VmOptimizationLevel
      const char* const* natives;    // name, hash, name, hash…, then nullptr
  };

  // An exported executable's whole main: info logs when PG_EXPORT_INFO=1, every listed native checked
  // in AotRegistry (one missing: "native fun '<name>' (<hash>) is not in this executable" on stderr, exit 1),
  // getArg as {argv[0], script, argv[1..]}, the program run and reported
  int runExported(int argc, char** argv, const ExportedProgram& program);
  ```
- Produces, `${CMAKE_BINARY_DIR}/export/pg_export_toolchain.h` (generated, never committed), namespace `pg::exporter::toolchain`:
  ```cpp
  const char* const compiler;          // CMAKE_CXX_COMPILER
  const char* const compileFlags[];    // CMAKE_CXX_FLAGS split, CMAKE_CXX17_EXTENSION_COMPILE_OPTION,
                                       // -DPG_MINIMAL_BUILD, -I each of ColumbaEngineMinimal's include dirs; nullptr-ended
  const char* const linkInputs[];      // $<TARGET_FILE:PgScriptHost>, $<TARGET_FILE:ColumbaEngineMinimal>; nullptr-ended
  const char* const linkFlags[];       // "-pthread", "-static-libstdc++", "-static-libgcc"; nullptr-ended
  const char* const genNatives;        // ${CMAKE_SOURCE_DIR}/tools/gen_natives.pg
  ```
  The environment variable `PG_EXPORT_CXX`, when set, replaces `compiler`. Task 5's failing-compiler test needs it.
- Produces, in `export.h`, namespace `pg::exporter`:
  ```cpp
  struct Request
  {
      std::string script;                  // as given: getArg(1) of the executable
      std::string output;
      VmOptimizationLevel level;
      std::filesystem::path dir;           // the temporary directory: program.pgc and natives.sz are in it
      std::vector<NativeOutcome> outcomes; // vm.nativeOutcomes
  };

  // A fresh temporary directory, temp_directory_path()/"pg_export_<pid>_<n>"
  std::filesystem::path makeTempDir();

  // payload.cpp's text: the bytes as an array, the script as an escaped C++ literal, the outcomes with a hash
  // as the natives list, and a main that returns pg::host::runExported(...)
  std::string payloadSource(const std::vector<char>& bytecode, const std::string& script,
                            VmOptimizationLevel level, const std::vector<NativeOutcome>& outcomes);

  // The recorded toolchain's command line compiling and linking sources into output (PG_EXPORT_CXX applied)
  std::vector<std::string> compileCommand(const std::vector<std::filesystem::path>& sources, const std::string& output);

  // Writes request.output from request.dir. 0: written, the temp dir removed, "Exported <output>" printed.
  // 1: what failed printed (the compiler's own output included), the temp dir kept and its path printed
  int exportProgram(const Request& request);
  ```
- `runFile` with `--export`: `dir = makeTempDir()`, compile only with `compiledFile = dir/"program.pgc"`, write `vm->typedNatives` to `dir/"natives.sz"` exactly as `--typed-natives` writes it. On a compile error, remove `dir` and stop. Otherwise call `exportProgram`. `PgCompiler` (no `PG_MINIMAL_BUILD`) logs "--export is PgCompilerBootstrap's: its VM is the one an exported program has" and writes nothing.

- [ ] **Step 1: Write the failing tests** in `test_export.cc`

  ```cpp
  // Helpers: bootstrap() = current_path()/"PgCompilerBootstrap"; write(path, text);
  // exportScript(script, out, extra flags) -> process::Result; runExe(exe, args, cwd, env) -> process::Result

  TEST(ExportPayload, EscapesTheScriptName)
  {
      const std::string text = exporter::payloadSource({'P', 'G'}, "a\"b\\c.pg", VmOptimizationLevel::O3, {});
      EXPECT_NE(text.find("\"a\\\"b\\\\c.pg\""), std::string::npos);
      EXPECT_NE(text.find("runExported"), std::string::npos);
  }

  TEST(Export, PlainScriptRunsStandalone)
  {
      // src/main.pg imports "lib" (src/lib.pg: fun twice(x) { return x * 2 }) and "string";
      // prints twice(21), getArg(2), and __dprint(toString(7))
      const auto exported = exportScript(src / "main.pg", dir / "prog", {});
      ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
      std::filesystem::remove_all(src);    // no script, no .pgc left behind

      const auto cli = /* the CLI run of a copy of the same two files, made before the removal */;
      const auto run = runExe(dir / "prog", {"hello"}, /* cwd */ elsewhere, {});
      EXPECT_EQ(run.code, 0);
      EXPECT_EQ(withoutBanner(cli.out), run.out);    // withoutBanner drops the "bytes per Value" line
      EXPECT_NE(run.out.find("42"), std::string::npos);
      EXPECT_NE(run.out.find("hello"), std::string::npos);
      EXPECT_TRUE(noTempDirsLeft());   // no pg_export_* directory from this export remains
  }

  TEST(Export, RuntimeErrorExitsOne)
  {
      // print(1) then a call of an undefined global: same stdout as the CLI, exit 1
  }

  TEST(Export, PathsWithSpaces)
  {
      // script and out in dir / "with space"; the script prints getArg(1);
      // the export succeeds, and the run prints the script path exactly as given to --export
  }

  TEST(Export, ReexportReplaces)
  {
      // export print(1) to out, edit to print(2), export again to the same out: the run prints 2
  }
  ```

  Each test gets its own directory under `temp_directory_path()` and removes it at the end.

- [ ] **Step 2: Run them to make sure they fail**

  Run: `make test_compiler && ./test_compiler --gtest_filter='Export*'`
  Expected: build error, `export.h` not found. Once it builds and before Step 3, the export tests fail with a non-zero exit from `PgCompilerBootstrap`.

- [ ] **Step 3: Implement** the toolchain header, `export.cpp`, `runExported`, and the CLI flag. `exportProgram` runs `process::run(compileCommand({payload.cpp, natives.cpp when present}, …))`, the command being `{compiler, compileFlags…, sources…, linkInputs…, linkFlags…, "-o", output}`. Write `payload.cpp` and the outputs inside `request.dir`, then copy the linked binary to `request.output`. A failed link must leave no `<out>`, and must not delete an earlier `<out>` either. `test_compiler` doesn't compile `export.cpp`, so `payloadSource` reaches the `ExportPayload` test through `test_compiler`'s sources: add `examples/PgCompiler/export.cpp` to them, with the `${CMAKE_BINARY_DIR}/export` include dir.

- [ ] **Step 4: Run the tests**

  Run: `make PgCompilerBootstrap test_compiler && ./test_compiler --gtest_filter='Export*:ScriptHost.*'`
  Expected: all pass.

- [ ] **Step 5: Commit** the files above. Check `CMakeLists.txt` the same way as Task 2's commit step.

  ```bash
  git commit -m "PgScript: --export writes a standalone executable of a script (.pgc embedded)" -- <the task's files>
  ```

---

### Task 4: Natives in an export

**Files:**
- Modify: `/examples/PgCompiler/export.cpp`
- Test: `/test/pgcompiler/unit/test_export.cc`

**Interfaces:**
- Consumes: `Request::outcomes`, `dir/"natives.sz"` (Task 3), `toolchain::genNatives`.
- Produces: no new names. `exportProgram` now:
  - runs `process::run({read_symlink("/proc/self/exe"), genNatives, dir/"natives.sz", dir/"natives.cpp", "export"})` when an outcome has a hash, and links `natives.cpp`;
  - after "Exported <output>", prints one line per outcome without a hash, last:
    `native fun '<name>' stays interpreted (<script>:<line>: <reason>)`.

- [ ] **Step 1: Write the failing tests**

  ```cpp
  TEST(Export, NativesRunAsCxx)
  {
      // The day 2 shape: const order = "roygbv"; native fun getDist(prev: string, current: string) (as in
      // test/pgcompiler/examples/adventofcode2026/day2/part2.pg), and prints getDist("r", "y"), getDist("y", "r")
      const auto exported = exportScript(src / "main.pg", dir / "prog", {});
      ASSERT_EQ(exported.code, 0) << exported.out << exported.err;
      EXPECT_EQ(exported.out.find("stays interpreted"), std::string::npos);

      const auto run = runExe(dir / "prog", {}, dir, {{"PG_EXPORT_INFO", "1"}});
      EXPECT_EQ(run.code, 0);
      EXPECT_NE((run.out + run.err).find("native fun 'getDist': C++"), std::string::npos);
      EXPECT_NE(run.out.find("2\n4\n"), std::string::npos);
  }

  TEST(Export, InterpretedNativeIsExportedWithAWarning)
  {
      // native fun g(x: int): int { import "math" / return x + 1 }  print(g(1))
      const auto exported = exportScript(src / "main.pg", dir / "prog", {});
      ASSERT_EQ(exported.code, 0);
      const std::string out = exported.out + exported.err;
      const auto warning = out.find("native fun 'g' stays interpreted");
      ASSERT_NE(warning, std::string::npos);
      EXPECT_GT(warning, out.find("Exported"));                  // after the executable's path
      EXPECT_NE(out.find("has no typed AST form"), std::string::npos);

      const auto run = runExe(dir / "prog", {}, dir, {});
      EXPECT_EQ(run.code, 0);
      EXPECT_NE(run.out.find("2"), std::string::npos);
  }

  TEST(Export, MissingNativeStopsTheExecutable)
  {
      // write payloadSource({bytes of a compiled print(1)}, "s.pg", O3, {{"ghost", "0123456789abcdef", "", 1}})
      // to dir/"payload.cpp", process::run(exporter::compileCommand({dir/"payload.cpp"}, dir/"prog")),
      // then run it: code 1, run.err names 'ghost', and "1" is not printed (nothing ran)
  }
  ```

- [ ] **Step 2: Run them to make sure they fail**

  Run: `make test_compiler && ./test_compiler --gtest_filter='Export.Natives*:Export.Interpreted*:Export.Missing*'`
  Expected: `NativesRunAsCxx` fails on "native fun 'getDist': interpreted (no C++ for it)", and the warning test fails on the missing line.

- [ ] **Step 3: Implement** the generator step and the warning lines in `exportProgram`. If the generator fails, that is an export failure: print its output and keep the temp dir.

- [ ] **Step 4: Run the tests**

  Run: `make PgCompilerBootstrap test_compiler && ./test_compiler --gtest_filter='Export*'`
  Expected: all pass.

- [ ] **Step 5: Commit**

  ```bash
  git commit -m "PgScript: exports carry their natives as C++; the interpreted ones are listed" -- examples/PgCompiler/export.cpp test/pgcompiler/unit/test_export.cc
  ```

---

### Task 5: Failures, the refusals, docs and the speed check

**Files:**
- Modify: `/examples/PgCompiler/application.cpp`, `/examples/PgCompiler/main.cpp` (help text: `--export <file>  Write a standalone executable of the script (PgCompilerBootstrap only)`)
- Create: `/docs/compiler/EXPORT.md`
- Test: `/test/pgcompiler/unit/test_export.cc`

**Interfaces:**
- Consumes: everything above. Produces nothing new.

- [ ] **Step 1: Write the failing tests**

  ```cpp
  TEST(Export, CompileErrorWritesNothing)      // a syntax error: code != 0, no out, no pg_export_* dir left
  TEST(Export, RefusedNativeWritesNothing)     // native fun f(x) without a type: code != 0, no out, the typer's message shown
  TEST(Export, FailingCompilerKeepsTheTempDir) // PG_EXPORT_CXX=/bin/false: code != 0, no out, output names a pg_export_ dir that exists
  TEST(Export, RefusesOtherOutputs)            // --export with -c, with -o x, with --typed-natives x: code != 0, one line naming the
                                               // conflicting flag, nothing written
  TEST(Export, MissingOutputDirFails)          // out = dir/"nope"/"prog": code != 0, says the directory is missing, no file
  TEST(Export, CompilerRefuses)                // current_path()/"PgCompiler" --export: code != 0, output names PgCompilerBootstrap
  ```
  "code != 0" means the export command's own exit code. The CLI keeps exiting 0 for a plain run, but `--export` exits 1 when it writes nothing.

- [ ] **Step 2: Run them to make sure they fail**

  Run: `make test_compiler && ./test_compiler --gtest_filter='Export*'`
  Expected: the new tests fail (the export command exits 0, or the conflict isn't refused).

- [ ] **Step 3: Implement** the exit code of an export, the flag conflicts, the missing-directory check (before compiling anything), and the help line. Write `EXPORT.md`: the command, what's in the executable, what isn't (data files, other platforms, the Columba form), the interpreted-natives warning, `PG_EXPORT_INFO`, `PG_EXPORT_CXX`, and that it works from the build tree only.

- [ ] **Step 4: Run the whole suites**

  Run: `make PgCompilerBootstrap PgCompiler test_compiler test_aot && ./test_compiler && ./test_aot`
  Expected: all pass.

- [ ] **Step 5: Speed check (reported, not a test)**

  ```bash
  cd /home/corse/Documents/PgEngine
  ./release/PgCompilerBootstrap --export /tmp/claude-1000/day2 test/pgcompiler/examples/adventofcode2026/day2/part2.pg
  time ./release/PgCompilerBootstrap test/pgcompiler/examples/adventofcode2026/day2/part2.pg
  time /tmp/claude-1000/day2
  ```
  Expected: the same totals from both. Report both times and the export's own duration. Do the same for `benchmark/aot_experiment/natives/{pi,matmul,boids}.pg` if they run as plain scripts. If they need the bench host, say so and skip them.

- [ ] **Step 6: Commit**

  ```bash
  git commit -m "PgScript: export failures and refusals, docs" -- examples/PgCompiler/application.cpp examples/PgCompiler/main.cpp docs/compiler/EXPORT.md test/pgcompiler/unit/test_export.cc
  ```
