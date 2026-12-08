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
        // Nothing of the three: no dialog, no browser, no way to reach the files the game writes
#else
        a.nativeFileDialogs = true;
        a.playerOpenableFiles = true;
#endif

        return a;
    }
}
