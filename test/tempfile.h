#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#include "gtest/gtest.h"

namespace pg
{
    namespace test
    {
        // A file a test writes, in the system's temp folder rather than the folder the tests run from.
        // Named after the test, as ctest runs each test in its own process, possibly in parallel.
        // Removed when made and again when it goes: declare it before the Serializer or SaveManager
        // writing it, which write the file once more as they are destroyed.
        struct TempFile
        {
            TempFile(const std::string& prefix, const std::string& extension)
            {
                const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();

                path = (std::filesystem::temp_directory_path() / (prefix + "_" + info->test_suite_name() + "_" + info->name() + extension)).string();

                remove();
            }

            ~TempFile() { remove(); }

            TempFile(const TempFile&) = delete;
            TempFile& operator=(const TempFile&) = delete;

            void remove() const
            {
                std::error_code ec;
                std::filesystem::remove(path, ec);
            }

            std::string path;
        };
    }
}
