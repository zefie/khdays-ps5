/* What a home screen title lacks and a payload has: an environment, libraries to open, an end that is not a crash.
 * Only in the title build (port/tools/build_ps5_title.py), whose link sends these calls here (--wrap). */
#if defined(__PROSPERO__) && defined(KHDAYS_PS5_TITLE)
#include "ps5.h"

#include <ctype.h>
#include <errno.h>
#include <fnmatch.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VARIABLES 128

int sceSystemServiceLoadExec(const char *path, const char **arguments);

static struct {
    char *name, *value;
} variables[VARIABLES];
static int variable_count;
static pthread_mutex_t variables_lock = PTHREAD_MUTEX_INITIALIZER;

char *__wrap_getenv(const char *name);
int __wrap_setenv(const char *name, const char *value, int overwrite);
int __wrap_unsetenv(const char *name);
int __wrap_putenv(char *text);
void *__wrap_dlopen(const char *path, int mode);
void *__wrap_dlsym(void *library, const char *name);
int __wrap_dlclose(void *library);
char *__wrap_dlerror(void);
void catchReturnFromMain(int status);

static int find(const char *name)
{
    for (int i = 0; i < variable_count; ++i) {
        if (strcmp(variables[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

char *__wrap_getenv(const char *name)
{
    char *value;
    int i;
    if (name == NULL) {
        return NULL;
    }
    pthread_mutex_lock(&variables_lock);
    i = find(name);
    value = i >= 0 ? variables[i].value : NULL;
    pthread_mutex_unlock(&variables_lock);
    return value;
}

int __wrap_setenv(const char *name, const char *value, int overwrite)
{
    int i, result = 0;
    if (name == NULL || name[0] == '\0' || strchr(name, '=') != NULL || value == NULL) {
        errno = EINVAL;
        return -1;
    }
    pthread_mutex_lock(&variables_lock);
    i = find(name);
    if (i < 0 || overwrite) {
        char *copy = strdup(value), *name_copy = i < 0 ? strdup(name) : NULL;
        if (copy == NULL || (i < 0 && (name_copy == NULL || variable_count == VARIABLES))) {
            free(copy);
            free(name_copy);
            errno = ENOMEM;
            result = -1;
        } else {
            if (i < 0) {
                i = variable_count++;
                variables[i].name = name_copy;
            }
            variables[i].value = copy; /* the old one is left: a caller of getenv may hold it */
        }
    }
    pthread_mutex_unlock(&variables_lock);
    return result;
}

int __wrap_unsetenv(const char *name)
{
    int i;
    if (name == NULL || name[0] == '\0') {
        errno = EINVAL;
        return -1;
    }
    pthread_mutex_lock(&variables_lock);
    i = find(name);
    if (i >= 0) {
        variables[i] = variables[--variable_count];
    }
    pthread_mutex_unlock(&variables_lock);
    return 0;
}

int __wrap_putenv(char *text)
{
    char name[128];
    const char *equals = text != NULL ? strchr(text, '=') : NULL;
    if (equals == NULL || (size_t)(equals - text) >= sizeof(name)) {
        errno = EINVAL;
        return -1;
    }
    memcpy(name, text, (size_t)(equals - text));
    name[equals - text] = '\0';
    return __wrap_setenv(name, equals + 1, 1);
}

/* RADV, libc++, Lua and Dear ImGui name these, and no module a title is given has them. */
ssize_t readlink(const char *restrict path, char *restrict out, size_t size)
{
    (void)path;
    (void)out;
    (void)size;
    errno = EINVAL; /* not a link: a title's folder has none */
    return -1;
}

static int refused(void)
{
    errno = ENOSYS;
    return -1;
}

int link(const char *from, const char *to)
{
    (void)from;
    (void)to;
    return refused();
}

int symlink(const char *from, const char *to)
{
    (void)from;
    (void)to;
    return refused();
}

pid_t fork(void)
{
    return refused();
}

char *tmpnam(char *out)
{
    (void)out;
    return NULL;
}

long pathconf(const char *path, int name)
{
    (void)path;
    if (name == _PC_PATH_MAX) {
        return 1024;
    }
    errno = EINVAL;
    return -1;
}

static int fold(int c, int flags)
{
    return (flags & FNM_CASEFOLD) != 0 ? tolower((unsigned char)c) : (unsigned char)c;
}

/* What shim.c's searches ask of it: * and ?, the case folded or not; [ is a letter as any other. */
int fnmatch(const char *pattern, const char *text, int flags)
{
    const char *star = NULL, *star_text = NULL;
    while (*text != '\0') {
        if (*pattern == '*') {
            star = ++pattern;
            star_text = text;
        } else if (*pattern == '?' || (*pattern != '\0' && fold(*pattern, flags) == fold(*text, flags))) {
            ++pattern;
            ++text;
        } else if (star != NULL) {
            pattern = star;
            text = ++star_text;
        } else {
            return FNM_NOMATCH;
        }
    }
    while (*pattern == '*') {
        ++pattern;
    }
    return *pattern == '\0' ? 0 : FNM_NOMATCH;
}

int ps5_mkstemps(char *path, int suffix); /* the title's platform library */
int mkstemp(char *path)
{
    return ps5_mkstemps(path, 0);
}

/* No library of ours to open: Vulkan is in the program (third_party/sdl/ps5/SDL_ps5video.c). */
void *__wrap_dlopen(const char *path, int mode)
{
    (void)path;
    (void)mode;
    return NULL;
}

void *__wrap_dlsym(void *library, const char *name)
{
    (void)library;
    (void)name;
    return NULL;
}

int __wrap_dlclose(void *library)
{
    (void)library;
    return 0;
}

char *__wrap_dlerror(void)
{
    static char text[] = "a title opens no libraries";
    return text;
}

/* A system call the console refuses a title is SIGSYS, which would end it: the call fails instead, and is said. */
static void on_refused(int number)
{
    static volatile int said;
    (void)number;
    if (__atomic_fetch_add(&said, 1, __ATOMIC_RELAXED) < 3) {
        static const char text[] = "ps5: the console refused a system call\n";
        (void)!write(fileno(stderr), text, sizeof(text) - 1);
    }
}

/* exit() counts as a crash in a title: the system is asked to close it, and it is killed if that does not come. */
static void end_title(void)
{
    fflush(NULL);
    sceSystemServiceLoadExec("exit", NULL);
    sleep(5);
    kill(getpid(), SIGKILL);
}

void catchReturnFromMain(int status) /* the title's startup code, after main */
{
    (void)status;
    end_title();
}

__attribute__((constructor)) static void prepare(void)
{
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_refused;
    sigemptyset(&action.sa_mask);
    sigaction(SIGSYS, &action, NULL);
    atexit(end_title);
}
/* RADV gives sceAgcInit the version as the first argument, other homebrew (sm64-ps5) as the second, after a state.
 * Firmware 14.10's libSceAgc has an entry for each and both leave the other argument unused: given in both, it is
 * right whichever one the name leads to. */
int __real_sceAgcInit(uintptr_t first, uint32_t second);
int __wrap_sceAgcInit(uint32_t version);
int khdays_ps5_agc_result = -1; /* the console test says it */
int __wrap_sceAgcInit(uint32_t version)
{
    khdays_ps5_agc_result = __real_sceAgcInit(version, version);
    fprintf(stderr, "ps5: sceAgcInit(%u): 0x%08x\n", (unsigned)version, (unsigned)khdays_ps5_agc_result);
    return khdays_ps5_agc_result;
}
#else
typedef int khdays_ps5_title_not_here; /* no empty file */
#endif
