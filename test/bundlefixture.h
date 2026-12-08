#pragma once

#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>

#include "gtest/gtest.h"

#include "Files/filebackend.h"
#include "Files/overlaybackend.h"

namespace pg
{
    namespace test
    {
        // Files reachable only through the bundle while it lives: written under a fresh temp folder,
        // indexed, and read back by an OverlayFileBackend. Paths should start with bundle_<test name>/
        // so nothing in the cwd shadows them.
        struct BundleOnly
        {
            BundleOnly(std::initializer_list<std::pair<std::string, std::string>> list) : BundleOnly(std::map<std::string, std::string>(list.begin(), list.end())) {}

            explicit BundleOnly(const std::map<std::string, std::string>& files)
            {
                namespace fs = std::filesystem;

                const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                folder = (fs::temp_directory_path() / (std::string("pgbundle_") + info->test_suite_name() + "_" + info->name())).string();

                std::error_code ec;
                fs::remove_all(folder, ec);

                std::string index;

                // A std::map is sorted bytewise, as the index is
                for (const auto& [path, content] : files)
                {
                    auto full = fs::path(folder) / path;
                    fs::create_directories(full.parent_path());
                    std::ofstream(full, std::ios::binary) << content;
                    index += path + "\n";
                }

                auto root = folder;

                setFileBackend(std::make_unique<OverlayFileBackend>(index, [root](const std::string& path) -> std::optional<std::string> {
                    std::ifstream in(root + "/" + path, std::ios::binary);

                    if (not in)
                        return std::nullopt;

                    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                }));
            }

            ~BundleOnly()
            {
                setFileBackend(nullptr);

                std::error_code ec;
                std::filesystem::remove_all(folder, ec);
            }

            BundleOnly(const BundleOnly&) = delete;
            BundleOnly& operator=(const BundleOnly&) = delete;

            std::string folder;
        };
    }
}
