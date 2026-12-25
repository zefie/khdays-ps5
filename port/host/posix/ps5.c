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

#define DEFAULT_FOLDER "/data/homebrew/khdays"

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

/* stdout and stderr into `path`. Not freopen: the console's C library fails it and leaves the stream closed. */
static int open_log(const char *path)
{
    const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    int ok;
    if (file < 0) {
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
    if (argc > 0 && argv[0] != NULL && argv[0][0] == '/') {
        char *slash;
        snprintf(folder, sizeof(folder), "%s", argv[0]);
        slash = strrchr(folder, '/');
        if (slash != folder) {
            *slash = '\0';
        }
    }
    if (chdir(folder) != 0) {
        snprintf(text, sizeof(text), "cannot open %s: %s", folder, strerror(errno));
        khdays_ps5_notify(text);
    }
    if (!open_log("log.txt")) {
        snprintf(text, sizeof(text), "cannot write %s/log.txt: %s", folder, strerror(errno));
        khdays_ps5_notify(text);
    }
    fprintf(stderr, "ps5: built %s %s, started in %s, code at %p to %p (offsets are from %p)\n", __DATE__, __TIME__,
            folder, (void *)__text_start, (void *)__text_end, (void *)__image_start);
    setenv("HOME", folder, 1);
    setenv("LD_LIBRARY_PATH", folder, 0);
    setenv("KHDAYS_LOG", "1", 0); /* the session log on unless environment.txt says otherwise */
    read_environment();
}
#else
typedef int khdays_ps5_not_here; /* no empty file */
#endif
