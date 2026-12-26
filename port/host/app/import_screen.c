/* import_screen.h: drawn with first_start_notice.c's words and bar. */
#include "import_screen.h"

#include "../render/first_start_notice.h"
#include "../screens/ui_text.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>

#define FRAME_MS 100
#if defined(__PROSPERO__)
/* the size third_party/sdl/ps5/SDL_ps5video.c draws by the CPU */
#define WINDOW_W 1920
#define WINDOW_H 1080
#else
#define WINDOW_W 1280
#define WINDOW_H 720
#endif

static SDL_Window *window;
static SDL_Renderer *renderer;
static int opened, closed;

static void open_screen(void)
{
    SDL_Surface *surface;
    opened = 1;
    if (getenv("KHDAYS_HEADLESS") != NULL) {
        return;
    }
#if defined(__PROSPERO__)
    /* the CPU alone: else SDL shows the surface through Vulkan, whose picture is always 3840x2160, and this window
     * fills only its top left quarter */
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fprintf(stderr, "host: no screen for the import: %s\n", SDL_GetError());
        return;
    }
    window = SDL_CreateWindow("Kingdom Hearts 358/2 Days (native)", WINDOW_W, WINDOW_H, 0);
    surface = window != NULL ? SDL_GetWindowSurface(window) : NULL;
    renderer = surface != NULL ? SDL_CreateSoftwareRenderer(surface) : NULL;
    if (renderer == NULL) {
        fprintf(stderr, "host: no screen for the import: %s\n", SDL_GetError());
        if (window != NULL) {
            SDL_DestroyWindow(window);
            window = NULL;
        }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
}

static const char *words(int id)
{
    const char *text = khdays_text_in(id, khdays_language_of_system());
    return text != NULL ? text : khdays_text_in(id, KHDAYS_LANGUAGE_ENGLISH);
}

int khdays_import_screen(int title, int line, const char *detail, float done)
{
    static Uint64 drawn;
    static int last_title = -1, last_line = -1;
    char text[1024];
    SDL_Event event;
    if (!opened) {
        open_screen();
    }
    if (renderer == NULL) {
        return 1;
    }
    while (SDL_PollEvent(&event)) {
        closed |= event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED;
    }
    if (closed) {
        return 0;
    }
    if (title == last_title && line == last_line && done < 1.0f && SDL_GetTicks() - drawn < FRAME_MS) {
        return 1;
    }
    last_title = title;
    last_line = line;
    if (detail != NULL) {
        SDL_snprintf(text, sizeof(text), words(line), detail);
    } else {
        SDL_strlcpy(text, words(line), sizeof(text));
    }
    khdays_progress_draw(renderer, words(title), text, done);
    SDL_RenderPresent(renderer);
    SDL_UpdateWindowSurface(window);
    drawn = SDL_GetTicks();
    return 1;
}

void khdays_import_screen_close(void)
{
    if (renderer != NULL) {
        SDL_DestroyRenderer(renderer);
        renderer = NULL;
        SDL_DestroyWindow(window);
        window = NULL;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
    opened = 0;
}
