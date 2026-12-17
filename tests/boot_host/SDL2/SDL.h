#pragma once
enum { SDL_INIT_VIDEO=1, SDL_INIT_AUDIO=2, SDL_INIT_JOYSTICK=4 };
void SDL_SetMainReady();
int SDL_Init(int);
const char* SDL_GetError();
void SDL_Quit();
// No window, renderer or event API. Any launcher dependency breaks this build.
