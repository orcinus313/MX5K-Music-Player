/* Test-only preload: a 640x480 application on a panel that is 480x640.
 * As on plumOS, the application draws into a texture without knowing it, and
 * every frame is turned by 270 degrees on its way to the window. */
#define _GNU_SOURCE
#include <SDL.h>
#include <dlfcn.h>

#define REAL(name) static __typeof__(&name) real; if (!real) *(void **)&real = dlsym(RTLD_NEXT, #name)

static SDL_Texture *frame;

void SDL_GetWindowSize(SDL_Window *window, int *w, int *h) {
    (void)window;
    if (w) *w = 640;
    if (h) *h = 480;
}

int SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture) {
    REAL(SDL_SetRenderTarget);
    return real(renderer, texture ? texture : frame);
}

SDL_Texture *SDL_GetRenderTarget(SDL_Renderer *renderer) {
    REAL(SDL_GetRenderTarget);
    SDL_Texture *target = real(renderer);
    return target == frame ? NULL : target;
}

SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, int index, Uint32 flags) {
    REAL(SDL_CreateRenderer);
    SDL_Renderer *renderer = real(window, index, flags);
    if (renderer) {
        frame = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 640, 480);
        SDL_SetTextureBlendMode(frame, SDL_BLENDMODE_NONE);
        SDL_SetRenderTarget(renderer, frame);
    }
    return renderer;
}

void SDL_RenderPresent(SDL_Renderer *renderer) {
    REAL(SDL_RenderPresent);
    static int (*target)(SDL_Renderer *, SDL_Texture *);
    if (!target) *(void **)&target = dlsym(RTLD_NEXT, "SDL_SetRenderTarget");
    const SDL_Rect turned = {-80, 80, 640, 480};
    int w, h;
    float x, y;
    SDL_Rect view;
    SDL_RenderGetLogicalSize(renderer, &w, &h);
    SDL_RenderGetScale(renderer, &x, &y);
    SDL_RenderGetViewport(renderer, &view);
    target(renderer, NULL);
    SDL_RenderSetLogicalSize(renderer, 0, 0);
    SDL_RenderSetScale(renderer, 1, 1);
    SDL_RenderSetViewport(renderer, NULL);
    SDL_RenderCopyEx(renderer, frame, NULL, &turned, 270, NULL, SDL_FLIP_NONE);
    real(renderer);
    target(renderer, frame);
    SDL_RenderSetLogicalSize(renderer, w, h);
    SDL_RenderSetScale(renderer, x, y);
    SDL_RenderSetViewport(renderer, &view);
}
