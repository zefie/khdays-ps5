/* The words shown while the graphics card's programs are made the first time ("Compiling shaders - first
 * boot only"): on Vulkan with no pipeline cache yet, the AYN Odin's screen stayed black for up to four minutes. */
#ifndef KHDAYS_HOST_FIRST_START_NOTICE_H
#define KHDAYS_HOST_FIRST_START_NOTICE_H

#include <SDL3/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A title and a line under it, centred on black, and under them a bar filled to `done` (0 to 1; below 0: no bar).
 * Not presented. The rom_import screen's too (host/app/import_screen.c). */
void khdays_progress_draw(SDL_Renderer *r, const char *title, const char *line, float done);

/* The words with an empty bar, presented (they stay until the next picture). From here khdays_shader_made fills it. */
void khdays_first_start_notice(SDL_Renderer *r);
/* A pipeline was made (or refused) from `bytes` of shader code: the bar moves by them. Nothing outside a first
 * start. SDL's error is left as it was. */
void khdays_shader_made(size_t bytes);
#define KHDAYS_GRAPHICS_BYTES 4096u /* a graphics pipeline, whose shaders are several */
/* The bar full, and the first start over. */
void khdays_first_start_done(void);

#ifdef __cplusplus
}
#endif

#endif
