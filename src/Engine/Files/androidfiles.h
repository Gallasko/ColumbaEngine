#pragma once

namespace pg
{
    /**
     * @brief Android: the app's folder for what is written, the APK for what is shipped
     *
     * Enters the internal storage folder and installs an OverlayFileBackend over the bundle listed by
     * pg-assets.index. Run before anything reads a file. Compiled on Android only.
     */
    void installAndroidFiles();

    /**
     * @brief The orientations the game allows, as SDL_HINT_ORIENTATIONS takes them
     *
     * "LandscapeLeft LandscapeRight", "Portrait" or "LandscapeLeft LandscapeRight Portrait".
     * Defined per game, in the source pg_add_game generates into its library.
     */
    const char* androidOrientations();
}
