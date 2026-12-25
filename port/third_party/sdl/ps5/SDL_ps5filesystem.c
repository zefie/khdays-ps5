/* SDL3's system folders on the PS5: the program's own folder from its first argument, and /data for
 * the rest. After the SDL2 backend of ps5-payload-dev/SDL (zlib licence, as SDL). An altered source,
 * not part of SDL as released. */
#include "SDL_internal.h"

#ifdef SDL_FILESYSTEM_PS5

#include "../SDL_sysfilesystem.h"

#include <sys/stat.h>

const char **getargv(void); /* the payload SDK's crt */

char *SDL_SYS_GetBasePath(void)
{
    const char **argv = getargv();
    const char *slash = argv && argv[0] ? SDL_strrchr(argv[0], '/') : NULL;
    if (!slash || argv[0][0] != '/') {
        return SDL_strdup("/data/khdays/");
    }
    return SDL_strndup(argv[0], (size_t)(slash - argv[0]) + 1);
}

char *SDL_SYS_GetExeName(void)
{
    return NULL;
}

char *SDL_SYS_GetPrefPath(const char *org, const char *app)
{
    char *path = NULL;
    if (SDL_asprintf(&path, *org ? "/data/%s/%s/" : "/data/%s%s/", org, app) < 0) {
        return NULL;
    }
    for (char *c = path + 1; *c; ++c) {
        if (*c == '/') {
            *c = '\0';
            mkdir(path, 0777);
            *c = '/';
        }
    }
    return path;
}

char *SDL_SYS_GetUserFolder(SDL_Folder folder)
{
    SDL_Unsupported();
    return NULL;
}

#endif /* SDL_FILESYSTEM_PS5 */
