#pragma once

struct SDL_Window;

namespace Crescendo {
    void SetCrescendoWindowIcon(SDL_Window* window);
#ifdef __linux__
    void SetCrescendoDesktopId(const char* id);
#endif
}
