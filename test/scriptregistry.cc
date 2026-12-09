#include "stdafx.h"

#include "gtest/gtest.h"

#include "ECS/entitysystem.h"
#include "ECS/scriptregistry.h"
#include "ECS/scriptwatchersystem.h"

#include "Systems/coresystems.h"
#include "Compiler/vm.h"
#include "bundlefixture.h"
#include "mocklogger.h"

#include <filesystem>
#include <fstream>

namespace pg
{
    namespace test
    {
        namespace
        {
            namespace fs = std::filesystem;

            void writeFile(const fs::path& path, const std::string& content)
            {
                std::ofstream file(path, std::ios::trunc);
                file << content;
            }

            // Force a visible mtime change even on filesystems with coarse timestamps
            void bumpMtime(const fs::path& path)
            {
                auto mtime = fs::last_write_time(path);
                fs::last_write_time(path, mtime + std::chrono::seconds(2));
            }

            class ScriptRegistryTest : public ::testing::Test
            {
            protected:
                void SetUp() override
                {
                    // One directory per test: ctest runs each test in its own
                    // process, possibly in parallel, so a shared directory
                    // would be wiped by another test's TearDown mid-run.
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();

                    dir = fs::temp_directory_path() / (std::string("pg_scriptregistry_test_") + info->name());

                    std::error_code ec;
                    fs::remove_all(dir, ec);

                    fs::create_directories(dir);
                }

                void TearDown() override
                {
                    std::error_code ec;
                    fs::remove_all(dir, ec);
                }

                fs::path scriptPath(const std::string& name) const { return dir / name; }

                fs::path dir;
            };
        }

        TEST_F(ScriptRegistryTest, LoadRejectsInvalidExtension)
        {
            EntitySystem ecs;

            auto path = scriptPath("notascript.txt");
            writeFile(path, "var x = 1");

            EXPECT_EQ(ecs.scripts().load(path.string()), nullptr);
            EXPECT_EQ(ecs.scripts().nbWatchedScripts(), 0u);
        }

        TEST_F(ScriptRegistryTest, LoadCompilesPgAndCachesBytecode)
        {
            EntitySystem ecs;

            auto path = scriptPath("simple.pg");
            writeFile(path, "var x = 1 + 2\n");

            auto handle = ecs.scripts().load(path.string());

            ASSERT_NE(handle, nullptr);
            ASSERT_NE(handle->bytecode(), nullptr);
            EXPECT_FALSE(handle->bytecode()->empty());

            EXPECT_EQ(handle->source(), path.string());
            EXPECT_EQ(handle->compiled(), path.string() + "c");

            // The .pgc cache must exist on disk
            EXPECT_TRUE(fs::exists(path.string() + "c"));

            EXPECT_EQ(ecs.scripts().nbWatchedScripts(), 1u);
        }

        TEST_F(ScriptRegistryTest, LoadPrecompiledPgcDirectly)
        {
            auto path = scriptPath("precompiled.pg");
            writeFile(path, "var x = 40 + 2\n");

            // First load generates the .pgc
            {
                EntitySystem ecs;
                ASSERT_NE(ecs.scripts().load(path.string()), nullptr);
            }

            // A fresh ECS loads the .pgc without the source
            EntitySystem ecs2;

            auto handle = ecs2.scripts().load(path.string() + "c");

            ASSERT_NE(handle, nullptr);
            ASSERT_NE(handle->bytecode(), nullptr);
            EXPECT_FALSE(handle->bytecode()->empty());
        }

        // A program shipped compiled (columba --export-web): asked for hook.pg, only hook.pgc is there
        TEST_F(ScriptRegistryTest, LoadRunsAPgcWhoseSourceIsGone)
        {
            auto path = scriptPath("hook.pg");
            writeFile(path, "var x = 40 + 2\n");

            {
                EntitySystem ecs;
                ASSERT_NE(ecs.scripts().load(path.string()), nullptr);
            }

            fs::remove(path);

            MockLogger logger;
            EntitySystem ecs;

            auto handle = ecs.scripts().load(path.string());

            ASSERT_NE(handle, nullptr);
            ASSERT_NE(handle->bytecode(), nullptr);
            EXPECT_FALSE(handle->bytecode()->empty());
            EXPECT_EQ(handle->compiled(), path.string() + "c");

            // Nothing tried to compile the missing source
            EXPECT_EQ(logger.getNbError(), 0u);
        }

        // With its source there, a script is compiled as before: an edit is never hidden by an old .pgc
        TEST_F(ScriptRegistryTest, LoadStillCompilesAPresentSource)
        {
            auto path = scriptPath("edited.pg");
            writeFile(path, "var x = 1\n");

            std::vector<char> old;

            {
                EntitySystem ecs;
                auto handle = ecs.scripts().load(path.string());
                ASSERT_NE(handle, nullptr);
                old = *handle->bytecode();
            }

            writeFile(path, "var x = 1\nvar y = \"a longer script than before\"\n");

            EntitySystem ecs;
            auto handle = ecs.scripts().load(path.string());

            ASSERT_NE(handle, nullptr);
            EXPECT_NE(*handle->bytecode(), old);
        }

        TEST_F(ScriptRegistryTest, LoadDedupesSameSource)
        {
            EntitySystem ecs;

            auto path = scriptPath("shared.pg");
            writeFile(path, "var x = 1\n");

            auto first = ecs.scripts().load(path.string());
            auto second = ecs.scripts().load(path.string());

            ASSERT_NE(first, nullptr);
            EXPECT_EQ(first, second);
            EXPECT_EQ(ecs.scripts().nbWatchedScripts(), 1u);

            // Both users see the same bytecode object
            EXPECT_EQ(first->bytecode(), second->bytecode());
        }

        TEST_F(ScriptRegistryTest, ReloadSwapsBytecodeOnlyAfterApply)
        {
            EntitySystem ecs;

            auto path = scriptPath("reload.pg");
            writeFile(path, "var x = 1\n");

            auto handle = ecs.scripts().load(path.string());
            ASSERT_NE(handle, nullptr);

            auto oldCode = handle->bytecode();
            ASSERT_NE(oldCode, nullptr);

            ScriptReloadedEvent received;
            size_t callbackCount = 0;
            ecs.scripts().setReloadCallback([&](const ScriptReloadedEvent& event) {
                received = event;
                callbackCount++;
            });

            // Change the script to something that compiles to different bytecode
            writeFile(path, "var x = 1\nvar y = 2\nvar z = x + y\n");

            EXPECT_TRUE(ecs.scripts().reloadNow(path.string()));
            EXPECT_TRUE(ecs.scripts().hasPendingSwaps());

            // Not applied yet: callers still pin the old version
            EXPECT_EQ(handle->bytecode(), oldCode);

            ecs.scripts().applyPendingSwaps();

            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());

            auto newCode = handle->bytecode();
            ASSERT_NE(newCode, nullptr);
            EXPECT_NE(newCode, oldCode);
            EXPECT_NE(*newCode, *oldCode);

            EXPECT_EQ(callbackCount, 1u);
            EXPECT_TRUE(received.success);
            EXPECT_EQ(received.sourcePath, path.string());
            EXPECT_TRUE(received.error.empty());

            // A pinned copy taken before the swap stays intact (old VM runs are safe)
            EXPECT_FALSE(oldCode->empty());
        }

        TEST_F(ScriptRegistryTest, FailedReloadKeepsOldBytecode)
        {
            EntitySystem ecs;

            auto path = scriptPath("broken.pg");
            writeFile(path, "var x = 1\n");

            auto handle = ecs.scripts().load(path.string());
            ASSERT_NE(handle, nullptr);

            auto oldCode = handle->bytecode();
            ASSERT_NE(oldCode, nullptr);

            ScriptReloadedEvent received;
            ecs.scripts().setReloadCallback([&](const ScriptReloadedEvent& event) { received = event; });

            // Break the script mid-edit
            writeFile(path, ")))((( this is not valid pgscript\n");

            EXPECT_FALSE(ecs.scripts().reloadNow(path.string()));

            ecs.scripts().applyPendingSwaps();

            // The last good version keeps running
            EXPECT_EQ(handle->bytecode(), oldCode);

            EXPECT_FALSE(received.success);
            EXPECT_EQ(received.sourcePath, path.string());
            EXPECT_FALSE(received.error.empty());
        }

        TEST_F(ScriptRegistryTest, ReloadNowOnUnknownScriptFails)
        {
            EntitySystem ecs;

            EXPECT_FALSE(ecs.scripts().reloadNow("never/loaded.pg"));
            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());
        }

        TEST_F(ScriptRegistryTest, PollForChangesDetectsAndDebouncesMtimeChange)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            EntitySystem ecs;

            auto path = scriptPath("watched.pg");
            writeFile(path, "var x = 1\n");

            auto handle = ecs.scripts().load(path.string());
            ASSERT_NE(handle, nullptr);

            auto oldCode = handle->bytecode();

            ecs.scripts().setDebounceMs(0);

            // No change on disk: nothing staged
            ecs.scripts().pollForChanges();
            ecs.scripts().pollForChanges();
            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());

            writeFile(path, "var x = 1\nvar y = 2\nvar z = x + y\n");
            bumpMtime(path);

            // First poll observes the change, second poll sees it stable and reloads
            ecs.scripts().pollForChanges();
            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());

            ecs.scripts().pollForChanges();
            EXPECT_TRUE(ecs.scripts().hasPendingSwaps());

            ecs.scripts().applyPendingSwaps();

            auto newCode = handle->bytecode();
            ASSERT_NE(newCode, nullptr);
            EXPECT_NE(*newCode, *oldCode);

            // A reload resets the watch state: no further swaps without a new edit
            ecs.scripts().pollForChanges();
            ecs.scripts().pollForChanges();
            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());
        }

        TEST_F(ScriptRegistryTest, ExecuteOnceAppliesStagedSwaps)
        {
            EntitySystem ecs;

            auto path = scriptPath("frameswap.pg");
            writeFile(path, "var x = 1\n");

            auto handle = ecs.scripts().load(path.string());
            ASSERT_NE(handle, nullptr);

            auto oldCode = handle->bytecode();

            writeFile(path, "var x = 1\nvar y = 2\nvar z = x + y\n");

            ASSERT_TRUE(ecs.scripts().reloadNow(path.string()));
            ASSERT_TRUE(ecs.scripts().hasPendingSwaps());

            // The BasicTask applies swaps between frames
            ecs.executeOnce();

            EXPECT_FALSE(ecs.scripts().hasPendingSwaps());
            EXPECT_NE(*handle->bytecode(), *oldCode);
        }

        TEST_F(ScriptRegistryTest, WatcherSystemHotReloadsEndToEnd)
        {
#ifdef _WIN32
            GTEST_SKIP() << "it sets a file's time, which std::filesystem cannot do on Windows (MinGW)";
#endif

            EntitySystem ecs;

            auto* watcher = ecs.createSystem<ScriptWatcherSystem>();
            ASSERT_NE(watcher, nullptr);

            auto path = scriptPath("endtoend.pg");
            writeFile(path, "var x = 1\n");

            auto handle = ecs.scripts().load(path.string());
            ASSERT_NE(handle, nullptr);

            auto oldCode = handle->bytecode();

            ecs.scripts().setDebounceMs(0);

            writeFile(path, "var x = 1\nvar y = 2\nvar z = x + y\n");
            bumpMtime(path);

            // Each tick exceeds the poll interval, so every frame runs one poll:
            // frame 1 observes the change, frame 2 debounces + stages the swap,
            // frame 3's BasicTask applies it
            for (size_t i = 0; i < 3; i++)
            {
                ecs.sendEvent(TickEvent{500.0f});
                ecs.executeOnce();
            }

            auto newCode = handle->bytecode();
            ASSERT_NE(newCode, nullptr);
            EXPECT_NE(*newCode, *oldCode);
        }

        TEST(BundledReads, ARegisteredScriptFromTheBundle)
        {
            // h.pg compiled on disk, only its .pgc then goes to the bundle: a game ships its scripts compiled
            std::string pgc;
            {
                const fs::path work = fs::temp_directory_path() / "pg_bundledreads_script";
                fs::remove_all(work);
                fs::create_directories(work);
                writeFile(work / "h.pg", "var answer = 40 + 2\n");

                EntitySystem compileEcs;
                ASSERT_NE(compileEcs.scripts().load((work / "h.pg").string()), nullptr);

                std::ifstream in(work / "h.pgc", std::ios::binary);
                ASSERT_TRUE(in);
                pgc.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                in.close();   // Windows removes no open file
                fs::remove_all(work);
            }
            ASSERT_FALSE(pgc.empty());

            BundleOnly b({{"bundle_s/h.pgc", pgc}});

            EntitySystem ecs;

            auto handle = ecs.scripts().load("bundle_s/h.pgc");

            ASSERT_NE(handle, nullptr);
            ASSERT_NE(handle->bytecode(), nullptr);
            EXPECT_FALSE(handle->bytecode()->empty());

            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            auto function = vm->prepareCachedFunction(*handle->bytecode(), "bundled");
            ASSERT_NE(function, nullptr);
            ASSERT_EQ(vm->runPreparedFunction(function, 0, "bundled"), InterpretResult::OK);

            ASSERT_TRUE(IS_INT(vm->findGlobal("answer")));
            EXPECT_EQ(AS_INT(vm->findGlobal("answer")), 42);
        }

        TEST(BundledReads, ASourceOnlyScriptCompilesFromTheBundle)
        {
            // Only the source is shipped: the compile reads it from the bundle and dumps its .pgc in the cwd
            std::error_code ec;
            fs::remove_all("bundle_c", ec);

            BundleOnly b({{"bundle_c/sub/h.pg", "var answer = 40 + 2\n"}});

            EntitySystem ecs;

            auto handle = ecs.scripts().load("bundle_c/sub/h.pg");

            ASSERT_NE(handle, nullptr);
            ASSERT_NE(handle->bytecode(), nullptr);
            EXPECT_FALSE(handle->bytecode()->empty());
            EXPECT_TRUE(fs::exists("bundle_c/sub/h.pgc"));

            auto vm = std::make_unique<VM>();
            ecs.setupVm(*vm);

            auto function = vm->prepareCachedFunction(*handle->bytecode(), "bundled");
            ASSERT_NE(function, nullptr);
            ASSERT_EQ(vm->runPreparedFunction(function, 0, "bundled"), InterpretResult::OK);

            ASSERT_TRUE(IS_INT(vm->findGlobal("answer")));
            EXPECT_EQ(AS_INT(vm->findGlobal("answer")), 42);

            fs::remove_all("bundle_c", ec);
        }
    }
}
