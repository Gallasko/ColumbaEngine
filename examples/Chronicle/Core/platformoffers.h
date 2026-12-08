#pragma once

#include "Helpers/platform.h"

namespace pg
{
    // What Chronicle offers on a platform: pure functions of what it can do, so the table is
    // tested on a desktop

    // Export and Load: a dialog or a browser can carry the save in and out
    bool offersSaveTransfer(const PlatformAbilities& a);

    // The bug report: it can be sent, or written where the player can open it
    bool offersBugReport(const PlatformAbilities& a);

    // Analytics rows: only where a request can go out
    bool sendsAnalytics(const PlatformAbilities& a);

    // With no save, a first life of the player's own: where no command line can ask for one (a
    // browser, a phone), so a player never opens on the mockup's life
    bool beginsFreshWithoutSave(const PlatformAbilities& a);
}
