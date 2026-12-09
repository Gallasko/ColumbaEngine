#include "stdafx.h"

#include <cstdlib>
#include <fstream>
#include <iterator>

#include "gtest/gtest.h"

#include <SDL.h>

#include "Audio/audiosystem.h"
#include "ECS/entitysystem.h"

#include "bundlefixture.h"
#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        namespace
        {
            std::string readDisk(const std::string& path)
            {
                std::ifstream in(path, std::ios::binary);
                return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
            }

            // Opens the mixer on the dummy driver; the reason when it cannot
            bool openDummyAudio(std::string& why)
            {
                SDL_setenv("SDL_AUDIODRIVER", "dummy", 1);

                if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
                {
                    why = SDL_GetError();
                    return false;
                }

                if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 1024) < 0)
                {
                    why = Mix_GetError();
                    SDL_QuitSubSystem(SDL_INIT_AUDIO);
                    return false;
                }

                return true;
            }

            void closeDummyAudio()
            {
                Mix_CloseAudio();
                SDL_QuitSubSystem(SDL_INIT_AUDIO);
            }
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // The music streams from its bytes while it plays: the system keeps them
        TEST(Loaders, MusicOwnsItsBytes)
        {
            MockLogger logger;

            std::string why;

            if (not openDummyAudio(why))
                GTEST_SKIP() << why;

            const std::string bytes = readDisk("res/audio/OST/Normal.mp3");
            ASSERT_FALSE(bytes.empty());

            {
                EntitySystem ecs;
                auto* audio = ecs.createSystem<AudioSystem>();

                {
                    BundleOnly bundle{{"bundle_a/m.mp3", bytes}};

                    audio->onEvent(StartAudio{"bundle_a/m.mp3", 0});
                }

                EXPECT_NE(audio->music, nullptr);
                EXPECT_TRUE(Mix_PlayingMusic());

                // The mixer streams from the held buffer: let it read on after the source is gone
                SDL_Delay(300);
                EXPECT_TRUE(Mix_PlayingMusic());

                // A second start swaps the music and its bytes: the new one plays too
                {
                    BundleOnly second{{"bundle_a/m2.mp3", bytes}};

                    audio->onEvent(StartAudio{"bundle_a/m2.mp3", 0});
                }

                EXPECT_NE(audio->music, nullptr);
                SDL_Delay(300);
                EXPECT_TRUE(Mix_PlayingMusic());

                audio->closeSDLMixer();
            }

            closeDummyAudio();
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // The extension names the type, as Mix_LoadMUS(path) read it; no known extension leaves it to the bytes
        TEST(Loaders, MusicTypeFromTheExtension)
        {
            EXPECT_EQ(musicTypeFromExtension("res/audio/OST/Normal.mp3"), MUS_MP3);
            EXPECT_EQ(musicTypeFromExtension("res/audio/gm.OGG"), MUS_OGG);
            EXPECT_EQ(musicTypeFromExtension("a.wav"), MUS_WAV);
            EXPECT_EQ(musicTypeFromExtension("a.midi"), MUS_MID);
            EXPECT_EQ(musicTypeFromExtension("a.flac"), MUS_FLAC);
            EXPECT_EQ(musicTypeFromExtension("a.opus"), MUS_OPUS);
            EXPECT_EQ(musicTypeFromExtension("a.xm"), MUS_MOD);
            EXPECT_EQ(musicTypeFromExtension("a.txt"), MUS_NONE);
            EXPECT_EQ(musicTypeFromExtension("music"), MUS_NONE);
            EXPECT_EQ(musicTypeFromExtension("a.mp3/music"), MUS_NONE);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        // An MP3 the magic check misses (bytes before its tag) loads by its extension, as it did from its path
        TEST(Loaders, AMusicLoadsByItsExtension)
        {
            MockLogger logger;

            std::string why;

            if (not openDummyAudio(why))
                GTEST_SKIP() << why;

            const std::string bytes = std::string(512, '\0') + readDisk("res/audio/OST/Normal.mp3");
            ASSERT_GT(bytes.size(), 512u);

            {
                EntitySystem ecs;
                auto* audio = ecs.createSystem<AudioSystem>();

                {
                    BundleOnly bundle{{"bundle_e/m.mp3", bytes}, {"bundle_e/m", bytes}};

                    audio->onEvent(StartAudio{"bundle_e/m.mp3", 0});
                    EXPECT_NE(audio->music, nullptr);

                    // With no extension the bytes alone tell, and these do not
                    audio->onEvent(StartAudio{"bundle_e/m", 0});
                    EXPECT_EQ(audio->music, nullptr);
                }

                audio->closeSDLMixer();
            }

            closeDummyAudio();
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(Loaders, AnEffectFromTheBundleLoads)
        {
            MockLogger logger;

            std::string why;

            if (not openDummyAudio(why))
                GTEST_SKIP() << why;

            const std::string bytes = readDisk("res/audio/SFX/Shot1.mp3");
            ASSERT_FALSE(bytes.empty());

            {
                EntitySystem ecs;
                auto* audio = ecs.createSystem<AudioSystem>();

                {
                    BundleOnly bundle{{"bundle_a/s.mp3", bytes}};

                    audio->onProcessEvent(PlaySoundEffect{"bundle_a/s.mp3", 0});
                }

                auto it = audio->sfxDict.find("bundle_a/s.mp3");
                ASSERT_NE(it, audio->sfxDict.end());
                EXPECT_NE(it->second, nullptr);

                audio->closeSDLMixer();
            }

            closeDummyAudio();
        }
    }
}
