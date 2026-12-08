#include "platformoffers.h"

namespace pg
{
    bool offersSaveTransfer(const PlatformAbilities& a)
    {
        return a.nativeFileDialogs or a.browserTransfer;
    }

    bool offersBugReport(const PlatformAbilities& a)
    {
        return a.webRequests or a.playerOpenableFiles;
    }

    bool sendsAnalytics(const PlatformAbilities& a)
    {
        return a.webRequests;
    }

    bool beginsFreshWithoutSave(const PlatformAbilities& a)
    {
        return not a.launchArguments;
    }
}
