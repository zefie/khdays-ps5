/* Relative paths on the PS5. An app may not open one (EINVAL on 14.10, whatever websrv asks of the kernel), and
 * the port, SDL and libc++ all name files from the working folder. The linker sends their calls here
 * (--wrap, port/CMakeLists.txt); each path is made whole with the folder khdays_ps5_start set. */
#if defined(__PROSPERO__)
#include "ps5.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define ROOM 1024

static char folder[512];

void khdays_ps5_set_folder(const char *path)
{
    snprintf(folder, sizeof(folder), "%s", path);
}

/* `path` whole, in `room` when it was relative; NULL (errno set) when it does not fit. An empty path stays an
 * error of the call's own. */
static const char *whole(const char *path, char room[ROOM])
{
    int length;
    if (path == NULL || path[0] == '/' || path[0] == '\0' || folder[0] == '\0') {
        return path;
    }
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
        while (path[0] == '/') {
            ++path;
        }
    }
    if (path[0] == '\0' || strcmp(path, ".") == 0) {
        return folder;
    }
    length = snprintf(room, ROOM, "%s/%s", folder, path);
    if (length < 0 || length >= ROOM) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    return room;
}

#if defined(KHDAYS_PS5_TITLE)
/* The title's platform library has these (its link binds the plain names to them, so __real_ has none); lstat is
 * refused to a title, whose folder has no links. */
DIR *ps5_opendir(const char *path);
int ps5_statvfs(const char *path, struct statvfs *out);
int ps5_access(const char *path, int mode);
#define __real_opendir ps5_opendir
#define __real_statvfs ps5_statvfs
#define __real_access ps5_access
#define __real_lstat __real_stat
#endif

#define REAL(type, name, parameters) type __real_##name parameters;
REAL(FILE *, fopen, (const char *path, const char *mode))
REAL(FILE *, freopen, (const char *path, const char *mode, FILE *stream))
REAL(int, stat, (const char *path, struct stat *out))
REAL(int, mkdir, (const char *path, mode_t mode))
REAL(int, unlink, (const char *path))
REAL(int, remove, (const char *path))
REAL(int, truncate, (const char *path, off_t size))
#if !defined(KHDAYS_PS5_TITLE)
REAL(DIR *, opendir, (const char *path))
REAL(int, lstat, (const char *path, struct stat *out))
REAL(int, statvfs, (const char *path, struct statvfs *out))
REAL(char *, realpath, (const char *path, char *out))
#endif

#define WRAP(type, name, refused, parameters, call)                                                                    \
    type __wrap_##name parameters;                                                                                     \
    type __wrap_##name parameters                                                                                      \
    {                                                                                                                  \
        char room[ROOM];                                                                                               \
        const char *at = whole(path, room);                                                                            \
        return at == NULL && path != NULL ? (refused) : __real_##name call;                                            \
    }

WRAP(FILE *, fopen, NULL, (const char *path, const char *mode), (at, mode))
WRAP(FILE *, freopen, NULL, (const char *path, const char *mode, FILE *stream), (at, mode, stream))
WRAP(DIR *, opendir, NULL, (const char *path), (at))
WRAP(int, stat, -1, (const char *path, struct stat *out), (at, out))
WRAP(int, lstat, -1, (const char *path, struct stat *out), (at, out))
WRAP(int, statvfs, -1, (const char *path, struct statvfs *out), (at, out))
WRAP(int, mkdir, -1, (const char *path, mode_t mode), (at, mode))
WRAP(int, unlink, -1, (const char *path), (at))
WRAP(int, remove, -1, (const char *path), (at))
WRAP(int, truncate, -1, (const char *path, off_t size), (at, size))
#if defined(KHDAYS_PS5_TITLE)
WRAP(int, access, -1, (const char *path, int mode), (at, mode))

/* The C library's asks for the working folder and for links, and a title has neither. */
char *__wrap_realpath(const char *path, char *out);
char *__wrap_realpath(const char *path, char *out)
{
    char room[ROOM];
    struct stat info;
    const char *at = path != NULL ? whole(path, room) : NULL;
    if (at == NULL) {
        errno = path == NULL ? EINVAL : errno;
        return NULL;
    }
    if (__real_stat(at, &info) != 0) {
        return NULL;
    }
    return out != NULL ? strcpy(out, at) : strdup(at);
}

/* Always the title's own folder: a change of it is only looked at. */
int __wrap_chdir(const char *path);
int __wrap_chdir(const char *path)
{
    char room[ROOM];
    struct stat info;
    const char *at = path != NULL ? whole(path, room) : NULL;
    if (at == NULL || __real_stat(at, &info) != 0) {
        return -1;
    }
    if (strcmp(at, folder) != 0) {
        errno = S_ISDIR(info.st_mode) ? EPERM : ENOTDIR;
        return -1;
    }
    return 0;
}
#else
WRAP(char *, realpath, NULL, (const char *path, char *out), (at, out))
#endif

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...)
{
    char room[ROOM];
    const char *at = whole(path, room);
    int mode = 0;
    if (flags & O_CREAT) {
        va_list list;
        va_start(list, flags);
        mode = va_arg(list, int);
        va_end(list);
    }
    return at == NULL && path != NULL ? -1 : __real_open(at, flags, mode);
}

int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to)
{
    char room[ROOM], other[ROOM];
    const char *a = whole(from, room), *b = whole(to, other);
    return (a == NULL && from != NULL) || (b == NULL && to != NULL) ? -1 : __real_rename(a, b);
}

/* What std::filesystem::absolute puts before a relative path. */
char *__real_getcwd(char *out, size_t size);
char *__wrap_getcwd(char *out, size_t size);
char *__wrap_getcwd(char *out, size_t size)
{
    if (folder[0] == '\0') {
        return __real_getcwd(out, size);
    }
    if (out == NULL) {
        return strdup(folder);
    }
    if (strlen(folder) >= size) {
        errno = ERANGE;
        return NULL;
    }
    return strcpy(out, folder);
}
#else
typedef int khdays_ps5_paths_not_here; /* no empty file */
#endif
