# Android Build Target Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Any in-repo game opts into Android with one CMake call and gets an APK (or a signed AAB). It runs from one file layer that reads plain files on desktop and web and the APK's assets on Android.

**Architecture:**
- Every engine file call goes through a `FileBackend` installed at start-up. Desktop and web keep plain files. Android installs an overlay: first the app's private folder (made the current directory), then the APK, found through an index written at packing time.
- OpenGL ES code is shared with web under one macro, `PG_GLES`.
- An Android CMake tree builds each game as `libmain.so`. Gradle only packages it with SDL's Java code.
- A cross tree takes host-generated files from a native tree: by cache variables for dev, or automatically through `PG_HOST_TREE` for a release.

**Tech Stack:** C++17, SDL2 2.28.5 (vendored, with its Android Java code), the Android NDK + CMake toolchain file, Gradle / Android Gradle plugin, GoogleTest (`t1`, `test_chronicle`), CMake `-P` scripts, Writer figures (`/tools/writer/lib/flow.pg`).

**Spec:** `/docs/superpowers/specs/2026-12-08-android-build-design.md` (read it first; this plan argues from it).

## Global Constraints

- Desktop and web behave exactly as before: same paths, same save locations, same output. test_compiler, test_aot, test_chronicle and t1 pass unchanged, and Chronicle's rulecheck is byte-identical (Task 11).
- No `#ifdef __ANDROID__` in game code. In engine code it is allowed only in: `/src/Engine/Files/androidfiles.cpp`, `/src/Engine/Helpers/openglobject.h`, `/src/Engine/Helpers/platform.cpp`, `/src/Engine/engine.cpp`, `/src/Engine/window.cpp`.
- `ColumbaEngineMinimal` and `PgCompilerBootstrap` link no SDL: the file layer's core lives in the minimal sources, and the SDL reader lives only in `ColumbaEngine`.
- A relative path is resolved by the backend; an absolute path always goes straight to the OS.
- Index file: `pg-assets.index` at the asset root. One relative path per line, `/` separators, files only, sorted bytewise, no `./` prefix, `\n` endings.
- Android: ABIs `arm64-v8a` and `x86_64`, `minSdk 24`, `ANDROID_STL=c++_static`. SDL, SDL_mixer, SDL_net and freetype are linked statically into `libmain.so`; `getLibraries()` returns `{"main"}`.
- Signing secrets come only from the environment (`PG_ANDROID_KEYSTORE`, `PG_ANDROID_KEY_ALIAS`, `PG_ANDROID_KEYSTORE_PASSWORD`, `PG_ANDROID_KEY_PASSWORD`), never from the CMake cache.
- Build tools are CMake `-P` scripts or PgScript, never Python. Code comments are ASCII only, in the voice of the neighbouring code.
- Never `git stash`, `git checkout -- <file>` or reset: another session may edit this tree. Commit only the files a task lists, on `Chronicle`. No `Co-Authored-By` line.
- Desktop builds: `/home/corse/Documents/PgEngine/release`, `make -j4 <target>` (never bare `-j`). Web: `/em`, `/em-nothreads`. Android: `/android` (arm64-v8a) and `/android-x86_64`. The user runs anything they have not handed over; hand them ready-to-paste `!` commands.

## Review Focus

1. **A file both written and shipped.** A save written at `save/system.sz` must shadow a shipped `save/system.sz` on the next read. Test: Task 2 `Overlay.AWrittenFileShadowsTheBundledOne`.
2. **Paths spelled differently from the index.** `./res/x.png`, `res//x.png` and `res/sub/../x.png` must find `res/x.png` in the index. Test: Task 2 `Overlay.PathsAreNormalizedBeforeTheIndex`.
3. **A missing file reads exactly as before.** `openTextFile` gives `TextFile{path, ""}` and logs, with no exception; `readBytes` gives `std::nullopt`. Test: Task 1 `FileBackend.AMissingFileReadsAsBefore`.
4. **A buffer freed under a reader.** FreeType and SDL_mixer read lazily from the memory they are given: the font face and the playing music must own their bytes. Test: Task 3 `Loaders.AFontFromTheBundleOutlivesItsRead` and `Loaders.MusicOwnsItsBytes`.
5. **Killed in the background.** The save must be on disk before `SDL_APP_WILLENTERBACKGROUND` returns, since Android may kill the process right after. Test: Task 7 `Lifecycle.BackgroundSavesBeforeReturning`.

---

## Worked example

Followed through every task: Chronicle on a phone reads a shipped font and writes then reads back its save.

| Step | Desktop (unchanged) | Android |
|---|---|---|
| Start-up | cwd is where the game runs | `chdir("/data/user/0/com.columba.chronicle/files")`; the index is loaded from the APK |
| `readBytes("res/font/EBGaramond/EBGaramond-Regular.ttf")` | plain file under cwd | not in cwd; in the index; read from the APK through `SDL_RWFromFile` |
| Font built | `FT_New_Memory_Face` on those bytes, kept by the `FontAtlas` | same |
| `writeToFile("save/system.sz", ...)` | `save/system.sz` under cwd | `.../files/save/system.sz` (cwd), folders made as needed |
| `exists("save/system.sz")`, then read | plain file | found in cwd first, so the written file wins over any shipped one |
| `list("res/font", false)` | `std::filesystem` | union of cwd and the index: `res/font/CormorantGaramond`, `res/font/EBGaramond`, `res/font/font.png` |
| App goes to the background | (no such event) | `forceSaveNow()` writes `save/...` before the event returns; ECS paused |

---

### Task 0: Figures and the baselines

**Files:** Create `/docs/superpowers/plans/figures/android-build/figures.pg` (the pattern of `/docs/superpowers/plans/figures/instance-facts/figures.pg`: `draw(name, flow)` writing `<name>.svg` with `FIGURE_CSS` inline). One figure per task, on what it builds:

| Figure | Shows |
|---|---|
| `backend` | a path, absolute or not; absolute goes to the OS; relative goes to `fileBackend()`, which is desktop (plain) or overlay |
| `overlay` | the overlay's read: normalize, then cwd, then the index, then the bundle reader; and its write: cwd only, folders made |
| `loaders` | stbi / FreeType / SDL_mixer each fed bytes from `readBytes`, with who owns the bytes (atlas, music slot, chunk freed at once) |
| `abilities` | the four abilities by platform and the three Chronicle features each gates |
| `startup` | Android start: `SDL_main`, `installAndroidFiles`, engine root `""`, ES 3.0 context, DPI, lifecycle watch |
| `pack` | `<Game>Apk`: template, manifest and Gradle filled, `libmain.so` per ABI, assets + index, Gradle, then `.apk` / `.aab` |
| `host-pass` | `PG_HOST_TREE`: `cmake --build` host tools, then generated components and compiled rules feeding the Android tree |

- [ ] **Step 1: Figures.** Run `release/PgCompilerBootstrap docs/superpowers/plans/figures/android-build/figures.pg`. It prints `wrote ...` for each.
- [ ] **Step 2: Baselines, before any code changes.** With `S` any scratch folder:

```bash
mkdir -p $S && cd /home/corse/Documents/PgEngine && make -C release -j4 ChronicleRules ChronicleSolver
rm -rf $S/rules-base && cp -r examples/Chronicle/rules $S/rules-base
perf stat -e instructions release/ChronicleRules $S/rules-base $S/rules-base-out 2> $S/rules-compile-base.txt
CHRONICLE_SOLVER_CACHE=0 release/ChronicleSolver $S/rules-base examples/Chronicle/solver/rulecheck.pg $S/rulecheck-base.txt
```

  Expected: all exit 0. Task 11 runs the same into `-after` files.
- [ ] **Commit** the figures: `Android: figures for the build plan`

---

### Task 1: The file backend and the desktop backend

![backend](figures/android-build/backend.svg)

**How it's built:**
- One interface, one installed instance, with the desktop backend as the default.
- `UniversalFileAccessor` keeps its signatures and forwards to the backend. It gains `readBytes`, `listFolder`, `makeFolder`, `remove` and `copy`.
- `ResourceAccessor` (the Qt `:/` leftover) is deleted; nothing outside `filemanager.cpp` calls it. `FileAccessor` forwards to the backend; its only outside caller is `/examples/BasicTerminal/application.cpp`.

**Files:**
- Create: `/src/Engine/Files/filebackend.h`, `/src/Engine/Files/filebackend.cpp` (added to both source lists in `/CMakeLists.txt`, beside `filemanager.cpp` at lines 325 and 435)
- Modify: `/src/Engine/Files/filemanager.h`, `/src/Engine/Files/filemanager.cpp`
- Test: `/test/filemanager.cc` (in `t1`)

**Interfaces:**
- Produces:

```cpp
// filebackend.h
namespace pg
{
    enum class WriteMode { Truncate, Append };

    class FileBackend
    {
    public:
        virtual ~FileBackend() = default;

        virtual bool exists(const std::string& path) = 0;
        virtual bool isFolder(const std::string& path) = 0;
        virtual std::optional<std::string> read(const std::string& path) = 0;
        // Non-recursive: the files and folders directly in `folder`; recursive: every file under it.
        // Each as folder + "/" + name, sorted; empty when the folder is missing.
        virtual std::vector<std::string> list(const std::string& folder, bool recursive) = 0;
        virtual bool write(const std::string& path, std::string_view data, WriteMode mode) = 0;
        virtual bool makeFolder(const std::string& path) = 0;   // with its parents
        virtual bool remove(const std::string& path) = 0;       // a file, or a folder and all in it
        virtual bool copy(const std::string& from, const std::string& to) = 0;  // `from` may be bundled
    };

    // Plain files, relative paths from the current directory
    class DesktopFileBackend : public FileBackend { /* all overrides */ };

    FileBackend& fileBackend();
    void setFileBackend(std::unique_ptr<FileBackend> backend);  // nullptr puts a DesktopFileBackend back

    bool isAbsolutePath(const std::string& path);   // "/x", "C:/x", "C:\\x", "\\\\server\\x"
}

// filemanager.h, UniversalFileAccessor gains
static std::optional<std::string> readBytes(const std::string& filepath) noexcept;
static std::vector<std::string> listFolder(const std::string& foldername, bool recursive = false) noexcept;
static bool makeFolder(const std::string& path) noexcept;
static bool remove(const std::string& path) noexcept;
static bool copy(const std::string& from, const std::string& to) noexcept;
```

  Absolute paths are handled inside `DesktopFileBackend` (which is plain anyway) and inside `OverlayFileBackend` (Task 2). `writeToFile(file, data, truncate)` always writes with `WriteMode::Truncate`: today both values open with `std::ofstream::out`, which truncates. `Append` is reached only through the backend (Task 4's append native).

- [ ] **Red:** in `/test/filemanager.cc` add:
  - `FileBackend.TheDesktopBackendIsTheDefault`: `dynamic_cast<DesktopFileBackend*>(&fileBackend())` is not null.
  - `FileBackend.ReadsBinaryUnchanged`: write the bytes `"a\0b\r\nc"` (7 bytes) to a `TempFile`, `readBytes` returns them identical, size 7.
  - `FileBackend.AMissingFileReadsAsBefore`: `openTextFile("no/such.txt")` returns `{"no/such.txt", ""}`; `readBytes` returns `std::nullopt`; `exists` false.
  - `FileBackend.ListsAFolder`: in a temp folder with `a.txt`, `sub/b.txt`. Non-recursive gives `{dir+"/a.txt", dir+"/sub"}`; recursive gives `{dir+"/a.txt", dir+"/sub/b.txt"}`.
  - `FileBackend.AnInstalledBackendIsUsed`: a test backend whose `read` returns `"fake"` for every path. `openTextFile("x").data == "fake"`. After `setFileBackend(nullptr)`, the default is back.
  - `FileBackend.AbsolutePaths`: `isAbsolutePath` is true for `"/a"`, `"C:/a"`, `"C:\\a"`, and false for `"a"`, `"./a"`, `""`.

  Run `make -j4 t1 && ./t1 --gtest_filter='FileBackend.*'` in `/release`: fails to compile (`filebackend.h` missing).
- [ ] **Green:** implement. `./t1 --gtest_filter='FileBackend.*:universal_file_accessor_test.*'` all pass, the existing ones unchanged. `make -j4 test_compiler test_chronicle BasicTerminal` builds.
- [ ] **Commit:** `Engine: one file backend behind UniversalFileAccessor`

---

### Task 2: The overlay backend (cwd, then a bundle through its index)

![overlay](figures/android-build/overlay.svg)

**How it's built:**
- `OverlayFileBackend` holds a `DesktopFileBackend` for the writable half (the current directory) and, for the bundle, the parsed index plus a reader function.
- Every relative path is normalized first: drop `./`, collapse `//`, resolve `..`, turn `\` into `/`.
- Reads, `exists` and `isFolder` look in cwd, then in the bundle. `list` is the union of both, deduplicated and sorted. Writes, `makeFolder` and `remove` touch cwd only. `copy` reads through the overlay and writes to cwd.
- A folder exists in the bundle when some indexed path starts with `folder + "/"`.
- Pure C++ in the minimal sources: Android plugs in an SDL reader (Task 7); the tests plug in a reader over a temp folder.

**Files:**
- Create: `/src/Engine/Files/overlaybackend.h`, `/src/Engine/Files/overlaybackend.cpp` (both source lists)
- Create: `/test/bundlefixture.h`
- Test: `/test/filemanager.cc`

**Interfaces:**
- Consumes: Task 1's `FileBackend`, `DesktopFileBackend`, `setFileBackend`, `isAbsolutePath`.
- Produces:

```cpp
namespace pg
{
    using BundleReader = std::function<std::optional<std::string>(const std::string& relativePath)>;

    std::string normalizeRelativePath(const std::string& path);

    class OverlayFileBackend : public FileBackend
    {
    public:
        // indexText: the content of pg-assets.index
        OverlayFileBackend(const std::string& indexText, BundleReader reader);
        // all FileBackend overrides
    };
}

// test/bundlefixture.h: files reachable only through the bundle while it lives
namespace pg::test
{
    struct BundleOnly
    {
        // Writes each file under a fresh temp folder, writes its index, installs an
        // OverlayFileBackend reading from that folder; the destructor puts the desktop backend back
        explicit BundleOnly(const std::map<std::string, std::string>& files);
        ~BundleOnly();
        std::string folder;   // where the bundle's files are, not under cwd
    };
}
```

  Fixture paths start with `bundle_<test name>/`, so nothing in the tests' cwd shadows them.

- [ ] **Red:** in `/test/filemanager.cc` add:
  - `Overlay.ReadsABundledFile`: `BundleOnly b({{"bundle_x/res/a.txt", "A"}})`; `readBytes("bundle_x/res/a.txt") == "A"`; `exists` true; `std::filesystem::exists("bundle_x/res/a.txt")` false.
  - `Overlay.AWrittenFileShadowsTheBundledOne`: bundle `bundle_y/save/s.sz = "shipped"`; `writeToFile({"bundle_y/save/s.sz"}, "mine", true)`; `readBytes` gives `"mine"`; cleanup removes `bundle_y/` from cwd.
  - `Overlay.WritesNeverReachTheBundle`: after a write, the bundle folder's copy is unchanged.
  - `Overlay.PathsAreNormalizedBeforeTheIndex`: bundle `bundle_z/res/x.png`; `exists` is true for `"./bundle_z/res/x.png"`, `"bundle_z//res/x.png"`, `"bundle_z/res/sub/../x.png"` and `"bundle_z\\res\\x.png"`.
  - `Overlay.ListsTheUnionOfBoth`: bundle `bundle_l/f/a.txt`, `bundle_l/f/sub/b.txt`, and cwd file `bundle_l/f/c.txt`. Non-recursive gives `{".../a.txt", ".../c.txt", ".../sub"}`; recursive gives all three files; `isFolder("bundle_l/f/sub")` is true.
  - `Overlay.AnAbsolutePathGoesToTheOS`: a `TempFile` path reads through the overlay.
  - `Overlay.ACompilerImportFromTheBundle`: bundle `bundle_m/lib.pg` (`fun two() { return 2 }`) and `bundle_m/main.pg` (`import "lib"\nprint(two())`). The VM runs `bundle_m/main.pg` and prints `2`. This proves the compiler's import resolution needs no change; use the VM-from-file helper the other `t1` script tests use.

  Run `./t1 --gtest_filter='Overlay.*'`: fails to compile.
- [ ] **Green:** implement. `./t1 --gtest_filter='Overlay.*:FileBackend.*:universal_file_accessor_test.*'` all pass.
- [ ] **Commit:** `Engine: an overlay file backend, cwd first then an indexed bundle`

---

### Task 3: Textures, fonts and audio read through the layer

![loaders](figures/android-build/loaders.svg)

**How it's built:**

| Where | Change | Who owns the bytes |
|---|---|---|
| `/src/Engine/Renderer/renderer.cpp` `registerTextureHelper` | `readBytes` + `stbi_load_from_memory`, decoding split into `decodeImageFile` | freed right after decoding |
| `/src/Engine/UI/fontatlas.cpp` `FontAtlas::build` | `readBytes` + `FT_New_Memory_Face` | a `std::shared_ptr<const std::string>` member of `FontAtlas`, released after `FT_Done_Face` (moves carry it) |
| `/src/Engine/UI/uimodule.h` `ui.loadFont` | `std::ifstream(path).good()` becomes `UniversalFileAccessor::exists(path)` | |
| `/src/Engine/Audio/audiosystem.cpp` | `Mix_LoadMUS_RW(SDL_RWFromConstMem(...), 1)`, `Mix_LoadWAV_RW(..., 1)` | music: a `std::string musicBytes` member of `AudioSystem`, replaced only after `Mix_FreeMusic`; a chunk: decoded at load, bytes freed at once |

**Files:**
- Modify: the four files above, and `/src/Engine/UI/fontatlas.h`, `/src/Engine/Audio/audiosystem.h`, `/src/Engine/Renderer/renderer.h`
- Test: `/test/renderer.cc`, `/test/ttftext.cc`, and new `/test/audio.cc` (added to `t1`)

**Interfaces:**
- Consumes: `UniversalFileAccessor::readBytes`, `exists`; `test::BundleOnly`.
- Produces:

```cpp
// renderer.h
struct DecodedImage { int width = 0, height = 0, channels = 0; std::unique_ptr<unsigned char, void(*)(void*)> pixels{nullptr, stbi_image_free}; };
std::optional<DecodedImage> decodeImageFile(const std::string& path);   // RGBA, as stbi_load gave
```

- [ ] **Red:**
  - `Loaders.AnImageFromTheBundleDecodes` (`/test/renderer.cc`): bundle holding the bytes of `res/None.png` (read from disk in the test) under `bundle_i/n.png`. `decodeImageFile` gives the same width and height as `stbi_load("res/None.png")`.
  - `Loaders.AFontFromTheBundleOutlivesItsRead` (`/test/ttftext.cc`): bundle holding a font under `bundle_f/f.ttf`. Build a `FontAtlas` from it, then destroy the `BundleOnly` and delete its folder; rasterizing one more glyph through the atlas's face still succeeds. Use the atlas call `ttftext.cc` already tests.
  - `Loaders.MusicOwnsItsBytes` (`/test/audio.cc`): with `SDL_AUDIODRIVER=dummy` and `Mix_OpenAudio`, send `StartAudio{"bundle_a/m.mp3", 0}` with bytes copied from `res/audio/OST/Normal.mp3`, then destroy the bundle. `Mix_PlayingMusic()` is true. `GTEST_SKIP` with the SDL error if `Mix_OpenAudio` fails.
  - `Loaders.AnEffectFromTheBundleLoads` (`/test/audio.cc`): `PlaySoundEffect{"bundle_a/s.mp3", 0}` with bytes from `res/audio/SFX/Shot1.mp3`; the effect is in `sfxDict` and not null. Skip as above.

  Run `./t1 --gtest_filter='Loaders.*'`: fails to compile (`decodeImageFile`).
- [ ] **Green:** implement. `./t1` passes in full. Run `release/Chronicle` and `release/PixelJam`: fonts render and PixelJam's music plays (a manual look; say so in the report).
- [ ] **Commit:** `Engine: textures, fonts and audio read through the file layer`

---

### Task 4: The other engine readers

**How it's built:** the rule from the spec: a read of a file the game may ship goes through the layer; code that writes, or reads back what it wrote, stays as it is. Find the readers with:

```bash
grep -rnE "std::ifstream|ifstream |fs::exists|filesystem::exists|is_regular_file|directory_iterator|fopen\(" src/Engine --include=*.cpp --include=*.h | grep -vE "stb_image|stbi_image_write|tinyfiledialogs|nanosvg|json.hpp|Files/filebackend|Files/overlaybackend|Files/enginepaths"
```

| Where | Change |
|---|---|
| `/src/Engine/Loaders/Aseprite/asepriteloader.cpp` | `readBytes` into the json parser; its sibling image path keeps being built from the json's folder |
| `/src/Engine/ECS/scriptregistry.cpp` (`readAllBytes`, the hook source read) | `readBytes`. `last_write_time` stays: a missing mtime (`ec` set) already means "unchanged" |
| `/src/Engine/Compiler/chunk_serializer.cpp` (`deserializeFromFile`, `deserializeFunctionFromFile`) | `readBytes` into a `std::istringstream`, then the existing `std::istream` readers |
| `/src/Engine/Files/filemodule.h` (PgScript's file natives: the two reads) | `readBytes` / `openTextFile`. The writes, and the append, use `UniversalFileAccessor::writeToFile` / the backend's `Append` |
| `/src/Engine/Helpers/osmodule.cpp` `nativeListDir` | `isFolder` + `listFolder`, names taken after the last `/`, same errors |
| `/src/Engine/Scene/scenemodule.h` `is_regular_file` | `exists` and not `isFolder` |
| anything else the grep shows | by the rule; list each in the commit message |

`/src/Engine/Files/enginepaths.cpp`, `/src/Engine/Helpers/filedialog.cpp`, `/src/Engine/Project/*` and `/src/Editor/*` are desktop or editor only: leave them.

**Files:** Modify the files above. Test: `/test/scriptmodules.cc`, `/test/scriptregistry.cc`, `/test/filemanager.cc`.

**Interfaces:** Consumes Task 1 and Task 2 (`BundleOnly`).

- [ ] **Red:**
  - `BundledReads.APrecompiledModuleFromTheBundle` (`/test/filemanager.cc`): compile `lib.pg` to `.pgc` on disk with the VM's compile-to-file path, copy only the `.pgc` into a bundle `bundle_p/lib.pgc` beside a source `bundle_p/main.pg` that imports `lib`; it runs and prints what `lib` returns.
  - `BundledReads.ListDirSeesTheBundle` (`/test/scriptmodules.cc`): bundle `bundle_d/a.txt`, `bundle_d/s/b.txt`; a script `print(os.listDir("bundle_d"))` prints `[a.txt, s]`. Use the printing helper that file's other `os` tests use, and its exact list format.
  - `BundledReads.FileNativesReadTheBundle` (`/test/scriptmodules.cc`): bundle `bundle_r/t.txt = "hi"`; the file module's read native returns `"hi"`.
  - `BundledReads.ARegisteredScriptFromTheBundle` (`/test/scriptregistry.cc`): a handler script only in the bundle registers and its handler runs, using the registry calls that file already tests.

  Run `./t1 --gtest_filter='BundledReads.*'`: fails (files not found).
- [ ] **Green:** implement. `./t1` passes in full; `make -j4 test_compiler && ./test_compiler` and `make -j4 test_chronicle && ./test_chronicle` pass unchanged.
- [ ] **Commit:** `Engine: scripts, bytecode, aseprite and folder listing read through the file layer`

---

### Task 5: What the platform can do, and Chronicle hiding what it can't

![abilities](figures/android-build/abilities.svg)

**How it's built:** values from the spec's table.

| Ability | Desktop | Web | Android |
|---|---|---|---|
| `nativeFileDialogs` | true | false | false |
| `browserTransfer` | false | true | false |
| `webRequests` | false | true | false |
| `playerOpenableFiles` | true | false | false |

- Export/Load are offered when `nativeFileDialogs or browserTransfer`; the bug report when `webRequests or playerOpenableFiles`; analytics are sent when `webRequests`.
- `filedialog::hasNativeDialogs()` returns `platformAbilities().nativeFileDialogs`.
- Chronicle decides through three pure functions of the abilities, so the table is tested on desktop. Today's callers: `/examples/Chronicle/Scenes/lifeoptions.cpp` lines 540 and 582 (Export/Load), the bug-report button in `/examples/Chronicle/Scenes/lifereport.cpp` (`BugReport` near line 477), and analytics in `/examples/Chronicle/application.cpp` and `/examples/Chronicle/Scenes/lifescene.cpp` (`analytics->note`).
- A hidden button is not built: no gap is left in its row.

**Files:**
- Create: `/src/Engine/Helpers/platform.h`, `/src/Engine/Helpers/platform.cpp` (ENGINESOURCE)
- Create: `/examples/Chronicle/Core/platformoffers.h`, `/examples/Chronicle/Core/platformoffers.cpp` (in `CHRONICLE_CORE`)
- Modify: `/src/Engine/Helpers/filedialog.cpp`, the four Chronicle callers above
- Test: `/test/chronicle/platformoffers.cc` (in `test_chronicle`)

**Interfaces:**

```cpp
// platform.h
namespace pg
{
    struct PlatformAbilities
    {
        bool nativeFileDialogs = false;
        bool browserTransfer = false;
        bool webRequests = false;
        bool playerOpenableFiles = false;
    };

    PlatformAbilities platformAbilities();   // this build's row of the table
}

// platformoffers.h (Chronicle)
bool offersSaveTransfer(const pg::PlatformAbilities& a);
bool offersBugReport(const pg::PlatformAbilities& a);
bool sendsAnalytics(const pg::PlatformAbilities& a);
```

- [ ] **Red:** in `/test/chronicle/platformoffers.cc`:
  - `PlatformOffers.Desktop`: `{true, false, false, true}` gives transfer true, bug report true, analytics false.
  - `PlatformOffers.Web`: `{false, true, true, false}` gives true, true, true.
  - `PlatformOffers.Android`: `{false, false, false, false}` gives false, false, false.
  - `PlatformOffers.ThisBuildIsDesktop`: `platformAbilities()` equals the desktop row, and `filedialog::hasNativeDialogs()` is true.

  Run `make -j4 test_chronicle && ./test_chronicle --gtest_filter='PlatformOffers.*'`: fails to compile.
- [ ] **Green:** implement and switch the callers. `./test_chronicle` passes in full, and the Options page tests still find Export/Load on desktop.
- [ ] **Commit:** `Engine: platform abilities; Chronicle offers what the platform can do`

---

### Task 6: OpenGL ES shared by web and Android

**How it's built:**
- `PG_GLES` is defined at the top of `/src/Engine/Helpers/openglobject.h` when `__EMSCRIPTEN__` or `__ANDROID__` is set. That header is the one GL include hub. On Android it includes `<SDL2/SDL.h>` and `<GLES3/gl3.h>`, never GLEW; the `__linux__` branch must not catch Android, so test `__ANDROID__` first.
- `/src/Engine/Helpers/openglobject.cpp`: the shader prelude comes from `shaderPrelude()`. Under `PG_GLES` it is `"#version 300 es\nprecision mediump float;\n"`; otherwise `"#version 330 core\n"`.
- `/src/Engine/window.cpp` `Window::init`: under `PG_GLES`, an ES 3.0 context (`SDL_GL_CONTEXT_PROFILE_ES`, 3, 0) and no `glewInit`. Desktop keeps 3.3 core plus GLEW. The attribute block is today `#ifndef __EMSCRIPTEN__`; Android gets the ES attributes from it and keeps the colour, depth and double-buffer sizes.
- Every other `__EMSCRIPTEN__` near GL calls: grep `-n "__EMSCRIPTEN__" src/Engine/Renderer src/Engine/Helpers src/Engine/window.cpp src/Engine/UI`. Each becomes `PG_GLES` if it is about GL; it stays as it is if it is about the browser. List each decision in the commit message.
- The proving games' `main.cpp` (`/examples/EmptyAppTemplate`, `/examples/PixelJam`, `/examples/Chronicle`) drop their unused `GL/gl.h` / `SDL_opengl.h` includes and keep `<SDL2/SDL.h>` (whose `SDL_main.h` renames `main` on Android).

**Files:** Modify `/src/Engine/Helpers/openglobject.h`, `/src/Engine/Helpers/openglobject.cpp`, `/src/Engine/window.cpp`, the renderer files the grep selects, the three `main.cpp`. Test: `/test/rendermodule.cc`.

**Interfaces:** Produces `std::string shaderPrelude();` in `openglobject.h`.

- [ ] **Red:** `Gles.TheDesktopShaderPrelude`: `shaderPrelude() == "#version 330 core\n"`. Run `./t1 --gtest_filter='Gles.*'`: fails to compile.
- [ ] **Green:** implement. `./t1` passes, and `release/Chronicle` starts and renders. In `/em` and `/em-nothreads`, the user runs `make ChronicleWeb`; the headless playtest (memory "Chronicle headless playtest") starts a life.
- [ ] **Commit:** `Engine: PG_GLES, the OpenGL ES path shared by web and Android`

---

### Task 7: The app on Android: files, window, lifecycle

![startup](figures/android-build/startup.svg)

**How it's built:**
- `/src/Engine/Files/androidfiles.cpp`, compiled only into `ColumbaEngine` and only on Android (an `if(ANDROID)` in the source list), defines `installAndroidFiles()`:
  1. `chdir(SDL_AndroidGetInternalStoragePath())`;
  2. read `pg-assets.index` with `SDL_RWFromFile`;
  3. `setFileBackend(std::make_unique<OverlayFileBackend>(index, sdlReader))`, where `sdlReader` reads a relative path whole through `SDL_RWFromFile` (SDL tries internal storage, then the APK's assets);
  4. a missing index is logged as an error, and the backend is installed with an empty index.
- `Engine::exec` (`/src/Engine/engine.cpp`): on Android, `installAndroidFiles()` runs before `setEngineRoot`, and the engine root is `""`. The window is `SDL_WINDOW_FULLSCREEN | SDL_WINDOW_ALLOW_HIGHDPI` at the display's size; the config's width and height are ignored. `displayPixelRatio()` is `clamp(ddpi / 160, 1, 3)` from `SDL_GetDisplayDPI(0, ...)`, falling back to 1.
- **Orientation:** `SDL_HINT_ORIENTATIONS` is set from `pg::androidOrientations()`. That function is declared in `androidfiles.h` and defined in a small source that `pg_add_game` generates into each game's library (Task 8). The engine is one static library shared by every game, so a per-game value can't be a compile definition of the engine. The values are `"LandscapeLeft LandscapeRight"`, `"Portrait"` or `"LandscapeLeft LandscapeRight Portrait"`.
- Lifecycle, in `/src/Engine/window.cpp` through `SDL_AddEventWatch` (SDL requires these to be handled before the event returns):
  - `SDL_APP_WILLENTERBACKGROUND`: `ecs->forceSaveNow()`, then pause the ECS;
  - `SDL_APP_DIDENTERFOREGROUND`: `SDL_GL_MakeCurrent(window, context)`. If it fails, log "OpenGL context lost: restarting" and push `SDL_QUIT` (the spec's quit-on-context-loss). Otherwise resume the ECS.
  - The handler is `Window::onAppLifecycle(uint32_t sdlEventType)`, a plain member called by the watch, so desktop tests can drive it.
  - **Pausing:** if `EntitySystem::stop()` followed by `start()` resumes cleanly (the Red test shows it), use them. Otherwise add `EntitySystem::pause()` / `resume()` as a flag the tick loop honours. Report which.

**Files:**
- Create: `/src/Engine/Files/androidfiles.h`, `/src/Engine/Files/androidfiles.cpp`
- Modify: `/src/Engine/engine.cpp`, `/src/Engine/window.cpp`, `/src/Engine/window.h`, possibly `/src/Engine/ECS/entitysystem.h/.cpp`
- Test: `/test/ecssystem.cc`

**Interfaces:**
- Consumes: `OverlayFileBackend` (Task 2), `shaderPrelude`/`PG_GLES` (Task 6).
- Produces:

```cpp
// androidfiles.h (Android only)
void installAndroidFiles();
const char* androidOrientations();      // defined per game by the source pg_add_game generates (Task 8)

// window.h
void handleAppLifecycle(EntitySystem& ecs, uint32_t sdlEventType);   // save + pause, or resume
void Window::onAppLifecycle(uint32_t sdlEventType);   // the context check, then handleAppLifecycle
```

- [ ] **Red:** in `/test/ecssystem.cc`, with a window-less `EntitySystem`, through `handleAppLifecycle`:
  - `Lifecycle.BackgroundSavesBeforeReturning`: register a save callback (the one `forceSaveNow` runs) that sets a flag. After `handleAppLifecycle(ecs, SDL_APP_WILLENTERBACKGROUND)` returns, the flag is set and the ECS is not ticking (`isRunning()` false, or the new paused query).
  - `Lifecycle.ForegroundResumes`: after background then `SDL_APP_DIDENTERFOREGROUND`, a system's tick counter advances again within 200 ms.
  - `Lifecycle.OtherEventsDoNothing`: `SDL_APP_LOWMEMORY` changes nothing.

  Run `./t1 --gtest_filter='Lifecycle.*'`: fails to compile (`handleAppLifecycle`).
- [ ] **Green:** implement. `./t1` passes in full; desktop `release/Chronicle` unchanged. `androidfiles.cpp` is compiled in Task 8.
- [ ] **Commit:** `Engine: Android start-up, window and lifecycle`

---

### Task 8: The Android build tree

**How it's built:**
- **The user's setup**, written into a new `/docs/android.md`:
  - JDK 17 (`sudo apt install openjdk-17-jdk`);
  - the Android command-line tools;
  - `sdkmanager "platform-tools" "platforms;android-35" "build-tools;35.0.0" "ndk;<current LTS>"`, with the NDK version read from `sdkmanager --list`;
  - `ANDROID_HOME` and `ANDROID_NDK`.
  
  The builder checks Play's current targetSdk floor and writes it into `/docs/android.md` and Task 9's template. 35 is the floor at the time of writing.
- **Configure lines** in `/docs/android.md`:

```bash
cmake -S . -B android -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
cmake -S . -B android-x86_64 ... -DANDROID_ABI=x86_64 ...   # emulator
```

- **`/CMakeLists.txt`:**
  - `find_package(OpenGL)` and the GLEW subdirectory are skipped on `ANDROID`. Android links `GLESv3 EGL android log` instead of `libglew_static OpenGL::GL`. The SDL, SDL_mixer, SDL_net and freetype subdirectories build as on desktop, statically.
  - Every check meaning "cannot run host tools" becomes `CMAKE_CROSSCOMPILING` instead of `Emscripten`: the bootstrap block (line 551), component generation (line 804, with its message saying "cross build"), and every target that runs `PgCompilerBootstrap` or `pg_typed_natives`, plus `ChronicleRules` and `ChronicleSolver`. Web keeps the same behaviour, since Emscripten is cross-compiling.
  - On `ANDROID`: `BUILD_EDITOR` is forced OFF; `androidfiles.cpp` joins `ENGINESOURCE`.
- **`/cmake/ColumbaAndroid.cmake`** (included from `/CMakeLists.txt`) defines `pg_add_game(<target> <main.cpp>)`:
  - on Android, `add_library(<target> SHARED ...)` with `OUTPUT_NAME main`, and the target is recorded in the global property `PG_ANDROID_GAMES`;
  - also on Android, a `file(GENERATE)` source `<build>/<target>-orientation.cpp` defines `pg::androidOrientations()` (Task 7). It returns the target property `PG_ANDROID_ORIENTATIONS`, or `"LandscapeLeft LandscapeRight Portrait"` when the property is unset, so the library links before Task 9;
  - elsewhere, `add_executable`.
  
  EmptyApp, PixelJam and Chronicle (desktop definitions at lines 1607, 1557, 1977) switch to `pg_add_game`. At the end of `/CMakeLists.txt`, on Android, every executable target and every game not opted in (Task 9's `pg_android_app`) gets `EXCLUDE_FROM_ALL`, so `make` in `/android` builds only the engine and the Android games.

**Files:** Create `/cmake/ColumbaAndroid.cmake`, `/docs/android.md`. Modify `/CMakeLists.txt`.

- [ ] **Desktop unchanged:** in `/release`, `cmake . && make -j4 EmptyApp PixelJam Chronicle t1 test_compiler test_chronicle`. All build, and their test runs pass. In `/em`, `cmake . && make Chronicle` builds.
- [ ] **Android compiles:** the user installs the SDK (from `/docs/android.md`), then configures `/android` and runs `make EmptyApp PixelJam Chronicle` there. Expected: `android/libmain.so` per game (in each target's output folder), with `llvm-readelf -d` showing no `libSDL2.so` and no `libc++_shared.so` dependency.
- [ ] **Commit:** `Android: a build tree, games as libmain.so`

---

### Task 9: Packing an APK

![pack](figures/android-build/pack.svg)

**How it's built:**
- **`/templates/android/`**, the engine's own files only:
  - `settings.gradle`, `build.gradle`, `gradle.properties`, the Gradle wrapper (copied from `/import/SDL2-2.28.5/android-project`, the plugin version raised to one that supports the targetSdk chosen in Task 8);
  - `app/build.gradle.in` (namespace and applicationId `@PG_PACKAGE@`, `minSdk 24`, targetSdk and compileSdk from Task 8, `versionCode @PG_VERSION_CODE@`, `versionName "@PG_VERSION_NAME@"`, no `externalNativeBuild`, `jniLibs` from `app/src/main/jniLibs`, a release signing config read from the environment variables of the Global Constraints when set);
  - `app/src/main/AndroidManifest.xml.in` (SDL's manifest with `@PG_LABEL@`, `@PG_ORIENTATION@` as `android:screenOrientation`, OpenGL ES 3.0 required, activity `.GameActivity`);
  - `GameActivity.java.in` (`package @PG_PACKAGE@; public class GameActivity extends org.libsdl.app.SDLActivity { protected String[] getLibraries() { return new String[] { "main" }; } }`).
  
  SDL's Java code is copied at pack time from `/import/SDL2-2.28.5/android-project/app/src/main/java/org/libsdl/app/`, never duplicated in the repo.
- **`pg_android_app`** in `/cmake/ColumbaAndroid.cmake`:

```cmake
pg_android_app(<target>
    PACKAGE <id> LABEL <text>
    ORIENTATION landscape|portrait|sensor
    ASSETS <path>... [<path>@<dest>...]
    [ICON <png>] [VERSION_CODE <n>] [VERSION_NAME <text>]
    [HOST_TOOLS <target>...])      # used in Task 10
```

  It does nothing off Android. On Android:
  - it sets the target property `PG_ANDROID_ORIENTATIONS` to the value for `ORIENTATION`, which the `orientation.cpp` generated by `pg_add_game` (Task 8) picks up;
  - `<target>Apk` runs `/cmake/android_pack.cmake` with every value passed as `-D`;
  - `<target>Install` runs `adb install -r` and then `adb shell am start -n <id>/.GameActivity`.
  
  `ORIENTATION` maps to `sensorLandscape` / `portrait` / `fullSensor` in the manifest.
- **`/cmake/android_pack.cmake`** steps, into `<tree>/<target>-android/`:
  1. copy the template and SDL's Java code;
  2. fill the `.in` files;
  3. copy `libmain.so` into `jniLibs/<this ABI>/`, and from each tree in `PG_ANDROID_ABI_TREES` (a cache list of other Android trees) its `libmain.so` into `jniLibs/<that ABI>/`;
  4. copy each asset path (a file or a folder, `*.pgc` excluded from source folders, as web does) into `app/src/main/assets/`;
  5. write the index by calling `/cmake/android_index.cmake`;
  6. run `./gradlew assembleDebug`, or `bundleRelease assembleRelease` when `PG_ANDROID_KEYSTORE` is in the environment;
  7. copy the outputs to `<tree>/<target>.apk` / `<target>.aab`.
- **`/cmake/android_index.cmake`**: `-DROOT=<assets folder> -DOUT=<file>` writes the index in the Global Constraints' format. It is its own script so a desktop ctest can run it.
- EmptyApp opts in: `pg_android_app(EmptyApp PACKAGE com.columba.emptyapp LABEL "Empty App" ORIENTATION landscape ASSETS shader res/None.png res/logManager.pg res/setupRenderer.pg res/sysRegister.pg)`. The asset list follows what `EmptyApp` reads at start, the way `CHRONICLE_WEB_FILES` does for Chronicle.

**Files:** Create `/templates/android/...` (above), `/cmake/android_pack.cmake`, `/cmake/android_index.cmake`, `/test/android_index/` (fixture folder and `expected.index`). Modify `/cmake/ColumbaAndroid.cmake`, `/CMakeLists.txt` (the EmptyApp call, the ctest).

- [ ] **Red:** a desktop ctest `android_index_format`: `cmake -DROOT=test/android_index/assets -DOUT=<tmp> -P cmake/android_index.cmake`, then `cmake -E compare_files <tmp> test/android_index/expected.index`. The fixture holds `b.txt`, `a/z.png`, `a/b/c.pg`, `a/B.txt` and an empty folder `e/`. Expected, in bytewise order: `a/B.txt`, `a/b/c.pg`, `a/z.png`, `b.txt` (no `e/`). Run `ctest -R android_index_format` in `/release`: fails (no script).
- [ ] **Green:** the ctest passes. In `/android`, the user runs `make EmptyAppApk && make EmptyAppInstall` with an emulator started from `/android-x86_64`'s ABI (or a device). The app opens fullscreen and draws the empty scene; `adb logcat -s SDL ColumbaEngine` shows `Window created` and no file errors.
- [ ] **Commit:** `Android: pg_android_app packs an APK with its assets and their index`

---

### Task 10: Host files from a native tree, and the proving games

![host-pass](figures/android-build/host-pass.svg)

**How it's built:**
- **`PG_HOST_TREE`** (cache PATH, cross trees only):
  - `pg_android_app`'s `HOST_TOOLS` are gathered in the global property `PG_HOST_TOOLS`. At the end of `/CMakeLists.txt`, when `PG_HOST_TREE` is set, one target `pg_host_tools` runs `${CMAKE_COMMAND} --build ${PG_HOST_TREE} --target RegenerateComponents <PG_HOST_TOOLS...>` (no `-j`: the host tree's own setting applies).
  - `ColumbaEngine` and every `<Game>Apk` depend on `pg_host_tools`.
  - When `PG_HOST_TREE` is set and they are empty, `PREGENERATED_COMPONENTS_DIR` defaults to `${PG_HOST_TREE}/generated/Components` and `CHRONICLE_RULES_COMPILER` to `${PG_HOST_TREE}/ChronicleRules`. The generated component sources are marked `GENERATED` so configure doesn't need them yet.
  - Set by hand, those two variables win as today (the dev path).
- **Chronicle's compiled rules** are made by one function shared by web and Android, `chronicle_compiled_rules(<out-var>)`. It is moved out of the web section (lines 1398-1437) with the same custom command and stamp. Web output is unchanged. Android packs its output as `<out>@examples/Chronicle/rules`.
- **Chronicle opts in:**

```cmake
pg_android_app(Chronicle PACKAGE com.columba.chronicle LABEL "Chronicle" ORIENTATION sensor
    ASSETS ${CHRONICLE_WEB_FILES} <compiled rules>@examples/Chronicle/rules
    HOST_TOOLS ChronicleRules)
```

  `ORIENTATION sensor` is my call: Chronicle already has a phone layout. `CHRONICLE_WEB_FILES` moves above the web section, so both read one list. Without compiled rules, the sources are packed as on web, minus `*.pgc`.
- **PixelJam opts in:** `PACKAGE com.columba.pixeljam`, `ORIENTATION landscape`, assets from what it reads at start, including `res/audio`.
- **`/docs/android.md`** gets:
  - the release line: configure `/android` with `-DPG_HOST_TREE=/home/corse/Documents/PgEngine/release`, then `make ChronicleApk`;
  - the dev line: the two variables by hand;
  - the device checklist from the spec's Testing section.

**Files:** Modify `/CMakeLists.txt`, `/cmake/ColumbaAndroid.cmake`, `/docs/android.md`.

- [ ] **Web unchanged:** in `/em-nothreads`, `cmake . -DCHRONICLE_RULES_COMPILER=/home/corse/Documents/PgEngine/release/ChronicleRules && make ChronicleWeb`. `chronicle-web/` holds the same file list as before, and `Chronicle.data` has the same size (± the rules' own changes: none in this task).
- [ ] **Release pass:** in a fresh `/android` configured with `PG_HOST_TREE`, `make ChronicleApk` builds `ChronicleRules` in `/release` first (it shows in the output). The APK's `assets/examples/Chronicle/rules/` holds `.pgc` files (`unzip -l`).
- [ ] **Device checklist** (the user, on an emulator or a device; record the results in the task report):
  - EmptyApp starts, renders and takes touch;
  - Chronicle starts, plays the first months, and shows its fonts and UI; Export/Load, the bug report and analytics are absent;
  - PixelJam plays its music and effects;
  - after Home then back to the app, play continues;
  - after Home, `adb shell am kill com.columba.chronicle`, and reopening, the save is there;
  - rotation follows each game's orientation.
- [ ] **Commit:** `Android: PG_HOST_TREE release pass; Chronicle and PixelJam as Android apps`

---

### Task 11: The whole-branch checks

- [ ] **Suites in `/release`:** `make -j4 t1 test_compiler test_aot test_chronicle`, then run each. All pass. Give the counts against the counts at the plan's base commit.
- [ ] **Rules unchanged and import cost:** Task 0's commands into `-after` files. `cmp $S/rulecheck-base.txt $S/rulecheck-after.txt` is identical. The `instructions` count of the rules compile is within 1% of the base. If it is worse, the backend dispatch in `exists` is the suspect: report it, and don't tune without the user.
- [ ] **Web:** `make ChronicleWeb` in `/em` and `/em-nothreads`; the headless playtest starts a life.
- [ ] **Docs:** `/docs/android.md` holds setup, configure lines, dev and release passes, signing, the checklist, and the measured APK size of each proving game.
- [ ] **Commit:** `Android: results` (the numbers into the spec's new Results section).
