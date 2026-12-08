# Android

The engine builds for Android the way it builds for the web: a build tree of its own, made with
a toolchain file, where `make` builds the games. On Android a game is not an executable but a
shared library, `libmain.so`, that SDL's Java activity loads and enters through `SDL_main`
(the game's `main`, renamed by SDL's header). The engine, SDL, SDL_mixer, SDL_net and freetype
are all linked statically into it, with the C++ library (`c++_static`).

One tree per ABI:

| Tree | ABI | For |
|---|---|---|
| `/android` | `arm64-v8a` | phones and tablets |
| `/android-x86_64` | `x86_64` | the emulator |

Both use `minSdk 24` (Android 7.0).

## 1. Setup (once)

**JDK 17** (Gradle needs it to pack an APK):

```bash
sudo apt install openjdk-17-jdk
```

**The Android command-line tools.** Download "Command line tools only" for Linux from
<https://developer.android.com/studio#command-line-tools-only>. The zip holds a `cmdline-tools/`
folder, which `sdkmanager` wants at `cmdline-tools/latest/` under the SDK:

```bash
export ANDROID_HOME=$HOME/Android/Sdk
mkdir -p $ANDROID_HOME/cmdline-tools
unzip commandlinetools-linux-*_latest.zip -d $ANDROID_HOME/cmdline-tools
mv $ANDROID_HOME/cmdline-tools/cmdline-tools $ANDROID_HOME/cmdline-tools/latest
export PATH=$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$PATH
sdkmanager --licenses
```

**The platform, the build tools and the NDK.** Pick the NDK from the list: the newest `ndk;27.*`
(r27, the current LTS when this was written):

```bash
sdkmanager --list | grep -E '"?ndk;|platforms;android-3|build-tools;3'
sdkmanager "platform-tools" "platforms;android-36" "build-tools;36.0.0" "ndk;27.2.12479018"
```

`ndk;27.2.12479018` (r27c) is the recommended version; confirm it, or a later 27.x, is in
`sdkmanager --list` before installing. SDL 2.28 compiles the NDK's
`sources/android/cpufeatures/cpu-features.c`, which r27 still ships: a newer NDK that dropped it
fails at configure, inside SDL.

**The environment**, in `~/.bashrc` so every shell has it:

```bash
export ANDROID_HOME=$HOME/Android/Sdk
export ANDROID_NDK=$ANDROID_HOME/ndk/27.2.12479018
export PATH=$ANDROID_HOME/cmdline-tools/latest/bin:$ANDROID_HOME/platform-tools:$PATH
```

Check:

```bash
ls $ANDROID_NDK/build/cmake/android.toolchain.cmake $ANDROID_NDK/sources/android/cpufeatures/cpu-features.c
java -version          # 17
```

**An emulator** (optional, for `/android-x86_64`):

```bash
sdkmanager "emulator" "system-images;android-36;google_apis;x86_64"
avdmanager create avd -n columba36 -k "system-images;android-36;google_apis;x86_64"
$ANDROID_HOME/emulator/emulator -avd columba36
```

### Which API level to target

`targetSdk` and `compileSdk` are **36**, Google Play's floor: "Starting August 31 2026: New apps
and app updates must target Android 16 (API level 36) or higher" (Wear OS and Automotive OS apps
stay at 35), from <https://developer.android.com/google/play/requirements/target-sdk>. Play raises
it every year; check that page before a store upload. A sideloaded APK (`adb install`) is not held
to it.

## 2. Configure

From the repository root:

```bash
cmake -S . -B android -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release

# the emulator
cmake -S . -B android-x86_64 -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
      -DANDROID_ABI=x86_64 -DANDROID_PLATFORM=android-24 -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE=Release
```

The configure output says:

```
-- Android build (arm64-v8a, android-24, c++_static): no editor
-- Cross build: using committed generated components from .../src/Engine/Components/generated
-- Android: 3 games as libmain.so (PixelJam;EmptyApp;Chronicle); built by default: ColumbaEngine;EmptyApp
```

What an Android tree leaves out:

- **No host tools.** A cross build cannot run what it compiles, so `PgCompilerBootstrap`, the
  minimal engine, the VM-op regeneration, the component generation, the typed natives,
  `PgCompiler`, `ChronicleRules`, `ChronicleSolver`, `test_compiler`, `test_aot` and
  `aot_natives_bench` are not defined there (as in `/em`). The engine's components come from the
  committed seed (`src/Engine/Components/generated`), or from a native tree's with
  `-DPREGENERATED_COMPONENTS_DIR=<native-tree>/generated/Components`.
- **No editor, no GLEW, no desktop OpenGL.** It links OpenGL ES 3 (`GLESv3`, `EGL`), `android`
  and `log`.
- **Nothing but the engine in the default build.** Every other target (examples, tests, the
  vendored libraries' samples) is out of `make`'s default; a game is built when named. A game
  that opts in to packing (`pg_android_app`, section 5) joins the default.

## 3. Build

```bash
cd android
make EmptyApp Chronicle
```

Each game's library is written in a folder of its name, since every one is named `main`:
`android/EmptyApp/libmain.so`, `android/Chronicle/libmain.so`.

Check what it links: no `libSDL2.so`, no `libc++_shared.so`, only system libraries
(`libGLESv3.so`, `libEGL.so`, `libandroid.so`, `liblog.so`, `libOpenSLES.so`, `libdl.so`,
`libm.so`, `libc.so`, maybe `libz.so`):

```bash
$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf -d EmptyApp/libmain.so | grep NEEDED
```

And that SDL's entry points are there, since the Java side calls them by name:

```bash
$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-nm -D --defined-only EmptyApp/libmain.so \
    | grep -E ' (SDL_main|JNI_OnLoad|Java_org_libsdl_app_SDLActivity_nativeSetupJNI|Java_org_libsdl_app_HIDDeviceManager_HIDDeviceRegisterCallback)$'
```

Four lines expected.

And that it is linked for 16 KB pages (Play takes nothing else for Android 15+ targets, and a
device with 16 KB pages cannot load anything else): every `LOAD` segment says `0x4000` in its
`Align` column:

```bash
$ANDROID_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf -l EmptyApp/libmain.so | grep LOAD
```

## 4. A game on Android

A game target is made with `pg_add_game` (from `/cmake/ColumbaAndroid.cmake`) instead of
`add_executable`; the rest of its definition is unchanged:

```cmake
pg_add_game(EmptyApp examples/EmptyAppTemplate/main.cpp)
target_sources(EmptyApp PRIVATE examples/EmptyAppTemplate/application.cpp)
target_link_libraries(EmptyApp PRIVATE ColumbaEngine)
```

Off Android it is `add_executable`. On Android it is a shared library named `main`, and a small
generated source (`android/<Game>-orientation.cpp`) defines `pg::androidOrientations()`, the
orientations the engine gives SDL: the target property `PG_ANDROID_ORIENTATIONS`, or all of them
(`LandscapeLeft LandscapeRight Portrait`) when it is unset.

The game's code needs no `#ifdef`: the engine's start-up (`pg::Engine::exec`) sets up the files,
the window and the lifecycle on Android.

**An Android game must run through `pg::Engine`** (`engine.setConfig`, `engine.setSetupFunction`,
`engine.exec()`, as `/examples/EmptyAppTemplate/application.cpp` and
`/examples/Chronicle/application.cpp` do): a game that runs its own loop on a `pg::Window` skips
that start-up, and finds none of the files shipped in its APK.

## 5. Packing an APK

A game opts in with `pg_android_app`, beside its definition (it does nothing off Android):

```cmake
pg_android_app(EmptyApp
    PACKAGE     com.columba.emptyapp
    LABEL       "Empty App"
    ORIENTATION landscape
    ASSETS      shader res/None.png res/logManager.pg res/setupRenderer.pg res/sysRegister.pg
                res/menu/LightBlueTexture.png res/object/cursor.png res/object/slider.png
                res/TetrisRes/tiles res/font/font.png
)
```

| Argument | |
|---|---|
| `PACKAGE` | the application id, which also names the activity's Java package |
| `LABEL` | the name under the icon |
| `ORIENTATION` | `landscape`, `portrait` or `sensor`: the manifest's `sensorLandscape`, `portrait` or `fullSensor`, and the same orientations given to SDL |
| `ASSETS` | what the game reads: files and folders of the source tree, at the same path in the APK (folders without their `*.pgc`); `<path>@<dest>` puts one elsewhere; a path the build made is absolute and needs its `@<dest>` |
| `ICON` | the launcher icon, a png (SDL's when not given) |
| `VERSION_CODE`, `VERSION_NAME` | 1 and `1.0` when not given |
| `HOST_TOOLS` | the native tools the game's files are made with (host files, the next step) |

The list of `ASSETS` follows what the game reads, as `CHRONICLE_WEB_FILES` does for the web: the
engine's files (`shader`, `res/None.png`, `res/logManager.pg`, `res/setupRenderer.pg`,
`res/sysRegister.pg`), the textures `res/setupRenderer.pg` loads, then the game's own. A file left
out is a file the game cannot find on the device. `pg-assets.index`, the list of every file in
the APK's assets that the engine reads instead of the APK, is written by the pack.

It adds two targets:

- **`<Game>Apk`** makes `<tree>/<Game>-android/`, the Android project: `/templates/android/` with
  SDL's Java code, the manifest and `build.gradle` filled in, `libmain.so` under
  `jniLibs/<abi>/`, the assets and their index. Gradle (the wrapper, Gradle 8.13 with the Android
  Gradle plugin 8.13.0) packs it into `<tree>/<Game>.apk`. Gradle only packs: the native code is
  the tree's own `make`.
- **`<Game>Install`** packs it, installs it with `adb install -r`, and starts it.

**One APK for devices and the emulator.** The cache list `PG_ANDROID_ABI_TREES` names the other
Android trees whose `libmain.so` join the APK, each under its own ABI. Build the game there first:

```bash
cmake -S . -B android -DPG_ANDROID_ABI_TREES=$PWD/android-x86_64    # once, on top of the configure above
make -C android-x86_64 EmptyApp
```

Without it the APK holds `arm64-v8a` only: right for a phone, not for an `x86_64` emulator.

**Pack, install, check:**

```bash
cd android
make EmptyAppApk          # android/EmptyApp.apk
make EmptyAppInstall      # on the device adb sees (a phone over USB, or the emulator)
adb logcat -s SDL ColumbaEngine
```

What the engine prints (stdout and stderr, which Android throws away) is sent to logcat under
`ColumbaEngine` from the start of `pg::Engine::exec`: `Window created` shows there, and so does a
file the game could not find. A crash is under `AndroidRuntime` and `DEBUG`.

The first pack downloads Gradle and the plugin (a few hundred MB, into `~/.gradle`).

### Signing a release

Without a keystore, `<Game>Apk` makes a debug-signed APK (`assembleDebug`), which installs with
`adb` but is not for a store. With these four variables in the environment it makes a release
instead: `bundleRelease` and `assembleRelease`, signed, into `<tree>/<Game>.aab` (for Play) and
`<tree>/<Game>.apk`. They are read by Gradle from the environment only, never written in the
CMake cache or the project:

```bash
export PG_ANDROID_KEYSTORE=$HOME/keys/columba-release.jks   # an absolute path
export PG_ANDROID_KEY_ALIAS=columba
export PG_ANDROID_KEYSTORE_PASSWORD=...
export PG_ANDROID_KEY_PASSWORD=...
make EmptyAppApk
```

A keystore, once (keep it and its passwords: an app on Play is updated with the same key):

```bash
keytool -genkeypair -v -keystore $HOME/keys/columba-release.jks -alias columba \
        -keyalg RSA -keysize 4096 -validity 10000
```

A release needs a higher `VERSION_CODE` each upload.

## Known gaps

- **PixelJam does not build** on any platform today (`keyconfig.h`: `SaveElementEvent`
  undeclared; `Texture2DComponent::setViewport` missing). It is defined with `pg_add_game` like
  the others; making it build is part of the proving games step.
- **Not yet here:** taking host files from a native tree (`PG_HOST_TREE`), and the APKs of
  Chronicle and PixelJam.
