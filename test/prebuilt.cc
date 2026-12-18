#include "stdafx.h"

#include "gtest/gtest.h"

#include <string>

#include "columba_build_id.h"

TEST(BuildId, BuildIdIsSixteenHexDigits)
{
    const std::string id = COLUMBA_BUILD_ID;
    EXPECT_EQ(id.size(), 16u);
    EXPECT_EQ(id.find_first_not_of("0123456789abcdef"), std::string::npos);
    EXPECT_FALSE(std::string(COLUMBA_BUILD_COMMIT).empty());
}
