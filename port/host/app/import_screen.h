/* The screen while the game's data is made from the player's ROM (runtime/core/rom_import.cpp), before the game's own
 * window and the graphics card: a window drawn by the CPU, closed again before the game opens its own. */
#ifndef KHDAYS_HOST_IMPORT_SCREEN_H
#define KHDAYS_HOST_IMPORT_SCREEN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Shows two texts of ui_text.h, `line` with its %s as `detail` (NULL: it has none), and a bar at `done` (0 to 1; below
 * 0: none). The window opens at the first call; the same texts are drawn at most ten times a second. Without a display
 * nothing is shown. 0 when the player closed the window. */
int khdays_import_screen(int title, int line, const char *detail, float done);
void khdays_import_screen_close(void);

#ifdef __cplusplus
}
#endif

#endif
