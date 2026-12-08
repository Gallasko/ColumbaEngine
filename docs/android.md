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
sdkmanager "platform-tools" "platforms;android-35" "build-tools;35.0.0" "ndk;27.2.12479018"
```

`ndk;27.2.12479018` (r27c) is the version I would take; confirm it, or a later 27.x, is in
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
sdkmanager "emulator" "system-images;android-35;google_apis;x86_64"
avdmanager create avd -n columba35 -k "system-images;android-35;google_apis;x86_64"
$ANDROID_HOME/emulator/emulator -avd columba35
```

### Which API level to target

`targetSdk` and `compileSdk` are **35**. That is Google Play's floor as this was written: new
apps and app updates must target Android 15 (API 35) since 31 August 2025. The number comes from
the build plan (`/docs/superpowers/plans/2026-12-08-android-build.md`, Task 8); nothing in the repo
or in SDL 2.28's docs gives a newer one (SDL's own `android-project` targets 34).

Play raises the floor every year, around August, to the Android version released the year
before: by now it is probably **API 36**. Check
<https://developer.android.com/google/play/requirements/target-sdk> before a store upload, and if
it moved, install `"platforms;android-36" "build-tools;36.0.0"` and raise the number in the
APK template. A sideloaded APK (`adb install`) is not held to it.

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
-- Android: 3 games as libmain.so (PixelJam;EmptyApp;Chronicle); built by default: ColumbaEngine
```

What an Android tree leaves out:

- **No host tools.** A cross build cannot run what it compiles, so `PgCompilerBootstrap`, the
  minimal engine, the VM-op regeneration, the component generation, the typed natives,
  `PgCompiler`, `ChronicleRules`, `ChronicleSolver`, `test_compiler`, `test_aot` and
  `aot_natives_bench` are not defined there (as in `/em`). The engine's components come from the
  committed seed (`src/Engine/Components/generated`), or from a native tree's with
  `-DPREGENERATED_COMPONENTS_DIR=/home/corse/Documents/PgEngine/release/generated/Components`.
- **No editor, no GLEW, no desktop OpenGL.** It links OpenGL ES 3 (`GLESv3`, `EGL`), `android`
  and `log`.
- **Nothing but the engine in the default build.** Every other target (examples, tests, the
  vendored libraries' samples) is out of `make`'s default; a game is built when named. A game
  that opts in to packing (`pg_android_app`, next step of the Android work) joins the default.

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

## Known gaps

- **PixelJam does not build** on any platform today (`keyconfig.h`: `SaveElementEvent`
  undeclared; `Texture2DComponent::setViewport` missing). It is defined with `pg_add_game` like
  the others; making it build is part of the proving games step.
- **EmptyApp** runs its own window loop (`examples/EmptyAppTemplate/application.cpp`) instead of
  `pg::Engine::exec`, so the Android start-up (files from the APK, fullscreen, orientation,
  background save) does not run for it yet.
- **Not yet here:** packing an APK (`pg_android_app`, `<Game>Apk`, `<Game>Install`) and taking
  host files from a native tree (`PG_HOST_TREE`). Until then a library is built but not
  installable.
