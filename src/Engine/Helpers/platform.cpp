#include "stdafx.h"

#include "platform.h"

namespace pg
{
    PlatformAbilities platformAbilities()
    {
        PlatformAbilities a;

#if defined(__EMSCRIPTEN__)
        a.browserTransfer = true;
        a.webRequests = true;
#elif defined(__ANDROID__)
        // None: no dialog, no browser, no way to reach the files the game writes, no command line
#else
        a.nativeFileDialogs = true;
        a.playerOpenableFiles = true;
        a.launchArguments = true;
#endif

        return a;
    }
}
