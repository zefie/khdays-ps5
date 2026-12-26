/* The PS5's start and its messages (ps5.c). */
#ifndef KHDAYS_PS5_H
#define KHDAYS_PS5_H

#if defined(__PROSPERO__)
/* First in main: the program's own folder as the working folder and HOME, log.txt there for stdout and
 * stderr (not in the game's title, which keeps no log), environment.txt's switches. */
void khdays_ps5_start(int argc, char **argv);
/* The folder relative paths are taken from (ps5_paths.c). */
void khdays_ps5_set_folder(const char *path);
/* A line on the TV (a system notification), in the kernel's log and in log.txt where there is one. */
void khdays_ps5_notify(const char *text);
/* The home screen title's ID; NULL in a payload. */
const char *khdays_ps5_title(void);
/* Where this program's code lies: its start (the link's address 0), and whether an address is in it. */
const void *khdays_ps5_image(void);
int khdays_ps5_is_code(const void *address);
#endif

#endif
