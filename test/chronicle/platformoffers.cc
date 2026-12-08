#include "stdafx.h"

#include <gtest/gtest.h>

#include "Core/platformoffers.h"
#include "Helpers/filedialog.h"
#include "Helpers/platform.h"

using namespace pg;

TEST(PlatformOffers, Desktop)
{
    const PlatformAbilities a{true, false, false, true, true};

    EXPECT_TRUE(offersSaveTransfer(a));
    EXPECT_TRUE(offersBugReport(a));
    EXPECT_FALSE(sendsAnalytics(a));
    EXPECT_FALSE(beginsFreshWithoutSave(a));
}

TEST(PlatformOffers, Web)
{
    const PlatformAbilities a{false, true, true, false, false};

    EXPECT_TRUE(offersSaveTransfer(a));
    EXPECT_TRUE(offersBugReport(a));
    EXPECT_TRUE(sendsAnalytics(a));
    EXPECT_TRUE(beginsFreshWithoutSave(a));
}

TEST(PlatformOffers, Android)
{
    const PlatformAbilities a{false, false, false, false, false};

    EXPECT_FALSE(offersSaveTransfer(a));
    EXPECT_FALSE(offersBugReport(a));
    EXPECT_FALSE(sendsAnalytics(a));
    EXPECT_TRUE(beginsFreshWithoutSave(a));
}

TEST(PlatformOffers, ThisBuildIsDesktop)
{
    EXPECT_TRUE(platformAbilities() == (PlatformAbilities{true, false, false, true, true}));
    EXPECT_TRUE(filedialog::hasNativeDialogs());
}
