#include "stdafx.h"

#include <gtest/gtest.h>

#include "Core/platformoffers.h"
#include "Helpers/filedialog.h"
#include "Helpers/platform.h"

using namespace pg;

TEST(PlatformOffers, Desktop)
{
    const PlatformAbilities a{true, false, false, true};

    EXPECT_TRUE(offersSaveTransfer(a));
    EXPECT_TRUE(offersBugReport(a));
    EXPECT_FALSE(sendsAnalytics(a));
}

TEST(PlatformOffers, Web)
{
    const PlatformAbilities a{false, true, true, false};

    EXPECT_TRUE(offersSaveTransfer(a));
    EXPECT_TRUE(offersBugReport(a));
    EXPECT_TRUE(sendsAnalytics(a));
}

TEST(PlatformOffers, Android)
{
    const PlatformAbilities a{false, false, false, false};

    EXPECT_FALSE(offersSaveTransfer(a));
    EXPECT_FALSE(offersBugReport(a));
    EXPECT_FALSE(sendsAnalytics(a));
}

TEST(PlatformOffers, ThisBuildIsDesktop)
{
    EXPECT_TRUE(platformAbilities() == (PlatformAbilities{true, false, false, true}));
    EXPECT_TRUE(filedialog::hasNativeDialogs());
}
