#pragma once

namespace pg
{
    /**
     * @brief What this platform can do for a game that asks, so a game hides what it cannot do
     * instead of testing which platform it is built for.
     *
     * nativeFileDialogs: the OS can show a save or open dialog (filedialog::askSavePath).
     * browserTransfer: a browser can offer a download and pick a file to upload.
     * webRequests: the game can send a request to a server (a bug report, analytics).
     * playerOpenableFiles: the player can open a file the game wrote, from outside the game.
     * launchArguments: the game is started with a command line it can be given options on.
     */
    struct PlatformAbilities
    {
        bool nativeFileDialogs = false;
        bool browserTransfer = false;
        bool webRequests = false;
        bool playerOpenableFiles = false;
        bool launchArguments = false;

        bool operator==(const PlatformAbilities& other) const
        {
            return nativeFileDialogs == other.nativeFileDialogs and browserTransfer == other.browserTransfer
               and webRequests == other.webRequests and playerOpenableFiles == other.playerOpenableFiles
               and launchArguments == other.launchArguments;
        }
    };

    // This build's row of the table: desktop, web or android
    PlatformAbilities platformAbilities();
}
