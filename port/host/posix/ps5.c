/* The PS5's start: the game is an ELF websrv's launcher runs, whose stdout and stderr nobody sees and whose
 * start folder is not promised. */
#if defined(__PROSPERO__)
#include "ps5.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(KHDAYS_PS5_TITLE)
#define DEFAULT_FOLDER "/app0" /* the title's own folder, writable where ShadowMountPlus mounts it */
#else
#define DEFAULT_FOLDER "/data/homebrew/khdays"
#endif

typedef struct NotifyRequest {
    char head[45];
    char message[3075];
} NotifyRequest;

int sceKernelSendNotificationRequest(int device, NotifyRequest *request, size_t size, int blocking);
int sceKernelDebugOutText(int channel, const char *text);

/* the SDK's linker script */
extern char __image_start[] __attribute__((visibility("hidden")));
extern char __text_start[] __attribute__((visibility("hidden")));
extern char __text_end[] __attribute__((visibility("hidden")));

const void *khdays_ps5_image(void)
{
    return __image_start;
}

int khdays_ps5_is_code(const void *address)
{
    return (const char *)address >= __text_start && (const char *)address < __text_end;
}

void khdays_ps5_notify(const char *text)
{
    static NotifyRequest request; /* not on a small stack; a line lost to a race is no harm */
    memset(&request, 0, sizeof(request));
    snprintf(request.message, sizeof(request.message), "358/2 Days: %s", text);
    sceKernelSendNotificationRequest(0, &request, sizeof(request), 0);
    sceKernelDebugOutText(0, request.message);
    sceKernelDebugOutText(0, "\n");
    fprintf(stderr, "ps5: %s\n", text);
    fflush(stderr);
}

const char *khdays_ps5_title(void)
{
#if defined(KHDAYS_PS5_TITLE)
    return KHDAYS_PS5_TITLE_ID;
#else
    return NULL;
#endif
}

#if defined(KHDAYS_PS5_TITLE) && !defined(KHDAYS_PS5_TITLE_LOG)
/* the game as a title keeps no log.txt */
#elif defined(KHDAYS_PS5_TITLE)
/* stdout and stderr become the log's stream: a title may not move descriptors (dup2 is refused). The last run's log
 * is kept beside it. */
static int open_log(const char *path)
{
    char before[600];
    FILE *file;
    snprintf(before, sizeof(before), "%s.before.txt", path);
    rename(path, before);
    file = fopen(path, "w");
    if (file == NULL) {
        return 0;
    }
    setvbuf(file, NULL, _IOLBF, 0); /* each line at once: a crash keeps every line before it */
    stdout = file;
    stderr = file;
    return 1;
}

/* The log in the first folder that takes it: a title is not root, and its own folder may be closed to it. */
static void open_title_log(void)
{
    static const char *const homes[] = {"/data/homebrew/" KHDAYS_PS5_TITLE_ID, "/app0", "/download0", "/temp0"};
    static char refused[1200];
    char path[512], text[1400];
    size_t used = 0;
    for (size_t i = 0; i < sizeof(homes) / sizeof(homes[0]); ++i) {
        snprintf(path, sizeof(path), "%s/log.txt", homes[i]);
        if (open_log(path)) {
            if (used != 0) {
                snprintf(text, sizeof(text), "the log is %s\n%s", path, refused);
                khdays_ps5_notify(text);
            }
            return;
        }
        used += (size_t)snprintf(refused + used, sizeof(refused) - used, "%s: %s\n", path, strerror(errno));
    }
    snprintf(text, sizeof(text), "no log:\n%s", refused);
    khdays_ps5_notify(text);
}
#else
/* stdout and stderr into `path`. Not freopen: the console's C library fails it and leaves the stream closed. */
static int open_log(const char *path)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int ok;
    if (file < 0) {
        fprintf(stderr, "ps5: the log's open was refused\n");
        return 0;
    }
    ok = dup2(file, STDOUT_FILENO) >= 0 && dup2(file, STDERR_FILENO) >= 0;
    if (file != STDOUT_FILENO && file != STDERR_FILENO) {
        close(file);
    }
    /* each line at once: a crash keeps every line before it */
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IOLBF, 0);
    return ok;
}
#endif

/* environment.txt: one NAME=value a line sets the port's switches (KHDAYS_...), as on Android. */
static void read_environment(void)
{
    char line[512];
    FILE *f = fopen("environment.txt", "r");
    if (f == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        char *equals = strchr(line, '=');
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] != '#' && equals != NULL && equals != line) {
            *equals = '\0';
            setenv(line, equals + 1, 1);
            fprintf(stderr, "ps5: environment.txt: %s=%s\n", line, equals + 1);
        }
    }
    fclose(f);
}

void khdays_ps5_start(int argc, char **argv)
{
    static char folder[512] = DEFAULT_FOLDER;
    char text[700];
#if defined(KHDAYS_PS5_TITLE)
    (void)argc;
    (void)argv;
#else
    if (argc > 0 && argv[0] != NULL && argv[0][0] == '/') {
        char *slash;
        snprintf(folder, sizeof(folder), "%s", argv[0]);
        slash = strrchr(folder, '/');
        if (slash != folder) {
            *slash = '\0';
        }
    }
#endif
    khdays_ps5_set_folder(folder);
    if (chdir(folder) != 0) {
        snprintf(text, sizeof(text), "cannot open %s: %s", folder, strerror(errno));
        khdays_ps5_notify(text);
    }
#if defined(KHDAYS_PS5_TITLE_LOG)
    open_title_log();
#elif !defined(KHDAYS_PS5_TITLE)
    /* by its full path: the console may refuse a relative one (EINVAL) */
    snprintf(text, sizeof(text), "%s/log.txt", folder);
    if (!open_log(text)) {
        snprintf(text, sizeof(text), "cannot write %s/log.txt: %s", folder, strerror(errno));
        khdays_ps5_notify(text);
    }
#endif
    fprintf(stderr, "ps5: built %s %s, started in %s, code at %p to %p (offsets are from %p)\n", __DATE__, __TIME__,
            folder, (void *)__text_start, (void *)__text_end, (void *)__image_start);
    setenv("HOME", folder, 1);
    setenv("LD_LIBRARY_PATH", folder, 0);
#if !defined(KHDAYS_PS5_TITLE)
    setenv("KHDAYS_LOG", "1", 0); /* the session log on unless environment.txt says otherwise */
#endif
    read_environment();
}
#else
typedef int khdays_ps5_not_here; /* no empty file */
#endif
