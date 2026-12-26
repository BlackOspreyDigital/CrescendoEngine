#include "CrescendoWindowIcon.hpp"

#include <SDL2/SDL.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include <stb/stb_image.h>

namespace Crescendo {
    void SetCrescendoWindowIcon(SDL_Window* window) {
        static constexpr unsigned char iconPng[] = {
#include "CrescendoIconBytes.inc"
        };
        int width, height;
        auto* pixels = stbi_load_from_memory(iconPng, sizeof(iconPng), &width, &height, nullptr, STBI_rgb_alpha);
        if (!pixels) return;

        if (auto* icon = SDL_CreateRGBSurfaceWithFormatFrom(pixels, width, height, 32,
                width * STBI_rgb_alpha, SDL_PIXELFORMAT_RGBA32)) {
            SDL_SetWindowIcon(window, icon);
            SDL_FreeSurface(icon);
        }
        stbi_image_free(pixels);
    }

#ifdef __linux__
    void SetCrescendoDesktopId(const char* id) {
        // SDL2 reads these before video initialization; sdl2-compat maps them to SDL_APP_ID.
        SDL_setenv("SDL_VIDEO_WAYLAND_WMCLASS", id, 0);
        SDL_setenv("SDL_VIDEO_X11_WMCLASS", id, 0);
    }
#endif
}
