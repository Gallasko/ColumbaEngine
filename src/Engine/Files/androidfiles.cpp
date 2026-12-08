#include "stdafx.h"

#include "androidfiles.h"

#include <memory>
#include <optional>
#include <string>

#include <unistd.h>

#include <SDL2/SDL.h>

#include "filebackend.h"
#include "overlaybackend.h"
#include "logger.h"

namespace pg
{
    namespace
    {
        static const char * const DOM = "Android files";

        // A file whole, by its relative path: SDL looks in the internal storage, then in the APK's assets
        std::optional<std::string> readThroughSdl(const std::string& path)
        {
            SDL_RWops* file = SDL_RWFromFile(path.c_str(), "rb");

            if (file == nullptr)
                return std::nullopt;

            size_t size = 0;

            // Closes the file
            void* data = SDL_LoadFile_RW(file, &size, 1);

            if (data == nullptr)
                return std::nullopt;

            std::string content(static_cast<const char*>(data), size);

            SDL_free(data);

            return content;
        }
    }

    void installAndroidFiles()
    {
        // Relative paths are written in the app's own folder (the saves live there)
        const char* storage = SDL_AndroidGetInternalStoragePath();

        if (storage == nullptr or chdir(storage) != 0)
            LOG_ERROR(DOM, "Cannot enter the internal storage: " << (storage ? storage : SDL_GetError()));

        auto index = readThroughSdl("pg-assets.index");

        if (not index)
            LOG_ERROR(DOM, "pg-assets.index is missing: no file shipped with the app can be found");

        setFileBackend(std::make_unique<OverlayFileBackend>(index.value_or(""), readThroughSdl));
    }
}
