#include "stdafx.h"

#include "audiosystem.h"

namespace pg
{
    namespace
    {
        static constexpr char const * DOM = "Audio";

        unsigned int BASE_NUMBER_OF_CHANNELS = 6;

        bool isOneOf(const char* extension, std::initializer_list<const char*> names)
        {
            for (const char* name : names)
            {
                if (SDL_strcasecmp(extension, name) == 0)
                    return true;
            }

            return false;
        }
    }

    // SDL_mixer 2.6's Mix_LoadMUS list: a music read from its bytes keeps the type its path gave
    Mix_MusicType musicTypeFromExtension(const std::string& path)
    {
        const auto dot = path.rfind('.');

        if (dot == std::string::npos)
            return MUS_NONE;

        const char* ext = path.c_str() + dot + 1;

        if (isOneOf(ext, {"WAV"}))
            return MUS_WAV;
        if (isOneOf(ext, {"MID", "MIDI", "KAR"}))
            return MUS_MID;
        if (isOneOf(ext, {"OGG"}))
            return MUS_OGG;
        if (isOneOf(ext, {"OPUS"}))
            return MUS_OPUS;
        if (isOneOf(ext, {"FLAC"}))
            return MUS_FLAC;
        if (isOneOf(ext, {"MPG", "MPEG", "MP3", "MAD"}))
            return MUS_MP3;
        if (isOneOf(ext, {"669", "AMF", "AMS", "DBM", "DSM", "FAR", "GDM", "IT", "MED", "MDL", "MOD", "MOL", "MTM", "NST", "OKT", "PTM",
                          "S3M", "STM", "ULT", "UMX", "WOW", "XM"}))
            return MUS_MOD;

        return MUS_NONE;
    }

    void AudioSystem::init()
    {
        LOG_THIS_MEMBER(DOM);

        // if (not Mix_Init(MIX_INIT_MP3))
        // {
        //     printf("Error audio: %s\n", Mix_GetError());
        // }

        if (Mix_OpenAudio(96000, MIX_DEFAULT_FORMAT, MIX_DEFAULT_CHANNELS, 1024) < 0)
        {
            printf("Error audio: %s\n", Mix_GetError());
            LOG_ERROR(DOM, "Erreur initialisation SDL_mixer : " << Mix_GetError());
            return;
        }

        printf("Audio is initialized\n");

        setNumberOfChannel(BASE_NUMBER_OF_CHANNELS);
    }

    void AudioSystem::setNumberOfChannel(unsigned int channel)
    {
        LOG_THIS_MEMBER(DOM);

        if (nbSoundEffectChannels < channel)
        {
            for (unsigned int i = channel; i < nbSoundEffectChannels; i++)
            {
                LOG_INFO(DOM, "Removing channel: " << i);

                Mix_HaltChannel(i);

                channels[i] = nullptr;
            }
        }

        if (nbSoundEffectChannels == 0)
        {
            LOG_INFO(DOM, "Increasing sound effect channel to size: " << channel);

            channels = new Mix_Chunk*[channel];

            // Set unallocated channels to nullptr
            for (unsigned int i = 0; i < channel; i++)
            {
                channels[i] = nullptr;
            }
        }
        else if (nbSoundEffectChannels > channel)
        {
            LOG_INFO(DOM, "Increasing sound effect channel to size: " << channel);

            auto tmp = new Mix_Chunk*[channel];

            memcpy(tmp, channels, nbSoundEffectChannels * sizeof(Mix_Chunk*));

            delete channels;

            channels = tmp;

            // Set unallocated channels to nullptr
            for (unsigned int i = nbSoundEffectChannels; i < channel; i++)
            {
                channels[i] = nullptr;
            }
        }

        Mix_AllocateChannels(channel);

        nbSoundEffectChannels = channel;

        soundEffectChannelEnable = true;
    }

    void AudioSystem::closeSDLMixer()
    {
        LOG_THIS_MEMBER(DOM);

        Mix_HaltMusic();
        Mix_HaltChannel(-1);

        // 2. Free all loaded effects (owned by sfxDict)
        for (auto &pair : sfxDict)
        {
            Mix_FreeChunk(pair.second);
        }

        sfxDict.clear();

        // 3. Free the music
        if (music)
            Mix_FreeMusic(music);

        // 4. Close SDL_mixer
        Mix_CloseAudio();
        Mix_Quit();

        if (soundEffectChannelEnable)
            delete[] channels;

        channels = nullptr;
        nbSoundEffectChannels = 0;
        soundEffectChannelEnable = false;
    }

    void AudioSystem::onEvent(const StartAudio& event)
    {
        LOG_THIS_MEMBER(DOM);

        if (music != nullptr)
        {
            Mix_HaltMusic();
            Mix_FreeMusic(music);
            music = nullptr;
        }

        auto bytes = UniversalFileAccessor::readBytes(event.song);

        if (not bytes)
        {
            LOG_ERROR(DOM, "Could not read the music: " << event.song);
            return;
        }

        // The old music is freed: its bytes can go
        musicBytes = std::move(*bytes);

        // The type from the extension first, as Mix_LoadMUS did from the path; the bytes tell it otherwise
        music = Mix_LoadMUSType_RW(SDL_RWFromConstMem(musicBytes.data(), static_cast<int>(musicBytes.size())), musicTypeFromExtension(event.song), 1);

        if (music == nullptr)
        {
            printf("Error audio: %s\n", Mix_GetError());
            LOG_ERROR(DOM, "Erreur chargement de la musique : " << Mix_GetError());
            return;
        }

        Mix_PlayMusic(music, event.loops);

        // Todo
        Mix_VolumeMusic(MIX_MAX_VOLUME * masterVolume * musicVolume);
        // Mix_VolumeMusic(MIX_MAX_VOLUME);
    }

    void AudioSystem::onEvent(const StopAudio&)
    {
        LOG_THIS_MEMBER(DOM);

        // Stop the music
        Mix_HaltMusic();
    }

    void AudioSystem::onEvent(const PauseAudio&)
    {
        LOG_THIS_MEMBER(DOM);

        // If music is not pause
        if (Mix_PausedMusic() == 0)
        {
            // We pause it
            Mix_PauseMusic();
        }
    }

    void AudioSystem::onEvent(const ResumeAudio&)
    {
        LOG_THIS_MEMBER(DOM);

        // If music is in pause
        if (Mix_PausedMusic() == 1)
        {
            // We resume it
            Mix_ResumeMusic();
        }
    }

    void AudioSystem::onProcessEvent(const PlaySoundEffect& event)
    {
        LOG_THIS_MEMBER(DOM);

        if (not soundEffectChannelEnable)
        {
            LOG_ERROR(DOM, "Sound effects are not enabled");
        }

        auto it = sfxDict.find(event.effect);

        Mix_Chunk *effect;

        if (it != sfxDict.end())
        {
            effect = it->second;
        }
        else
        {
            effect = nullptr;

            // A chunk is decoded at once: its bytes are freed when this scope ends
            if (auto bytes = UniversalFileAccessor::readBytes(event.effect))
                effect = Mix_LoadWAV_RW(SDL_RWFromConstMem(bytes->data(), static_cast<int>(bytes->size())), 1);

            sfxDict.emplace(event.effect, effect);
        }

        if (effect == nullptr)
        {
            LOG_ERROR(DOM, "Could not load effect: " << event.effect.c_str());
            return;
        }

        Mix_VolumeChunk(effect, MIX_MAX_VOLUME * masterVolume * sEffectVolume);

        auto channel = Mix_PlayChannel(event.channel, effect, event.loops);

        if (channel == -1)
        {
            // This is not an error just not enough channel so we skip the sfx
            LOG_MILE(DOM, "Could not play effect: " << event.effect.c_str());
        }
        else if (static_cast<unsigned int>(channel) > nbSoundEffectChannels)
        {
            LOG_ERROR(DOM, "Error in channel given by Mix_PlayChannel, given:  " << channel << " when only " << nbSoundEffectChannels << " are available !");
        }
        else
        {
            channels[channel] = effect;
        }
    }

    void AudioSystem::updateVolume()
    {
        LOG_THIS_MEMBER(DOM);

        Mix_VolumeMusic(MIX_MAX_VOLUME * masterVolume * musicVolume);

        for (unsigned int i = 0; i < nbSoundEffectChannels; i++)
        {
            if (channels[i] != nullptr)
                Mix_VolumeChunk(channels[i], MIX_MAX_VOLUME * masterVolume * sEffectVolume);
        }
    }

    void AudioSystem::execute()
    {
    }

}