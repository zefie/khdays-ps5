/* SDL3 video on the PS5: one fullscreen window, drawn by Vulkan, or by the CPU through a window surface
 * (SDL_GetWindowSurface: VideoOut opened here, 1920x1080). Only one of them holds the display: loading Vulkan
 * lets go of VideoOut, and after it there is no window surface. The Vulkan driver is Mesa's RADV as
 * libvulkan.so.1 (PacBrew's ps5-payload-mesa), opened directly -- the console has no Vulkan loader --
 * and its surface a VK_KHR_display one on VideoOut. After the SDL2 backend of ps5-payload-dev/SDL
 * (zlib licence, as SDL). An altered source, not part of SDL as released. */
#include "SDL_internal.h"

#ifdef SDL_VIDEO_DRIVER_PS5

#include "../SDL_sysvideo.h"
#include "../SDL_vulkan_internal.h"
#include "../../events/SDL_keyboard_c.h"
#include "../../events/SDL_mouse_c.h"
#include "../../events/SDL_windowevents_c.h"
#include "SDL_ps5tilemap.h"

#include <stdio.h>
#include <sys/types.h>
#include <sys/event.h>
#include <sys/mman.h>

/* What Mesa's VideoOut swapchain scans out, whatever is asked for. */
#define PS5_OUTPUT_WIDTH 3840
#define PS5_OUTPUT_HEIGHT 2160

/* The window surface's */
#define PS5_SURFACE_WIDTH 1920
#define PS5_SURFACE_HEIGHT 1080
#define PS5_BUFFERS_SIZE 0x4000000 /* direct memory for the two buffers scanned out */

typedef struct PS5_VideoBuf
{
    void *data;
    Uint64 junk[3];
} PS5_VideoBuf;

typedef struct PS5_VideoAttr
{
    Uint8 junk[80];
} PS5_VideoAttr;

int sceKernelAllocateMainDirectMemory(size_t size, size_t alignment, int type, intptr_t *physical);
int sceKernelMapDirectMemory(void **address, size_t size, int protection, int flags, intptr_t physical, size_t alignment);
size_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(intptr_t from, intptr_t to, size_t size, size_t alignment, int type, intptr_t *physical);
int sceKernelAvailableDirectMemorySize(intptr_t from, intptr_t to, size_t alignment, intptr_t *physical, size_t *size);
int sceKernelReleaseDirectMemory(intptr_t physical, size_t size);
int sceKernelCreateEqueue(struct kevent **queue, const char *name);
int sceKernelWaitEqueue(struct kevent *queue, struct kevent *event, int room, int *count, unsigned *timeout);
int sceKernelDeleteEqueue(struct kevent *queue);
int sceVideoOutOpen(int user, int type, int index, const void *parameter);
int sceVideoOutClose(int handle);
int sceVideoOutAddFlipEvent(struct kevent *queue, int handle, void *data);
int sceVideoOutDeleteFlipEvent(struct kevent *queue, int handle);
int sceVideoOutSetFlipRate(int handle, int rate);
int sceVideoOutSubmitFlip(int handle, int buffer, Uint32 mode, Sint64 argument);
void sceVideoOutSetBufferAttribute2(PS5_VideoAttr *attribute, Uint64 format, Uint32 tiling, Uint32 width, Uint32 height,
                                    Uint64 option, Uint32 dcc, Uint64 clear);
int sceVideoOutRegisterBuffers2(int handle, int set, int first, PS5_VideoBuf *buffers, int count,
                                PS5_VideoAttr *attribute, int option, void *reserved);

typedef struct PS5_NotifyRequest
{
    char head[45];
    char message[3075];
} PS5_NotifyRequest;
int sceKernelSendNotificationRequest(int device, PS5_NotifyRequest *request, size_t size, int blocking);

static struct
{
    int handle; /* VideoOut's; below 0: not open */
    struct kevent *queue;
    PS5_VideoBuf buffers[2];
    intptr_t physical;
    PS5_Tilemap *tiles;
    void *pixels; /* the window surface's */
    Uint32 frame;
    bool vulkan; /* Mesa holds the display until the process ends */
} out = { -1 };

int sceSystemServiceHideSplashScreen(void);

static void PS5_CloseOutput(void)
{
    if (out.queue) {
        if (out.handle >= 0) {
            sceVideoOutDeleteFlipEvent(out.queue, out.handle);
        }
        sceKernelDeleteEqueue(out.queue);
        out.queue = NULL;
    }
    if (out.handle >= 0) {
        sceVideoOutClose(out.handle);
        out.handle = -1;
    }
    if (out.buffers[0].data) {
        munmap(out.buffers[0].data, PS5_BUFFERS_SIZE);
        sceKernelReleaseDirectMemory(out.physical, PS5_BUFFERS_SIZE);
        SDL_zeroa(out.buffers);
        out.physical = 0;
    }
    PS5_Tilemap_Destroy(out.tiles);
    out.tiles = NULL;
}

static bool PS5_OutputError(const char *call, int error)
{
    PS5_CloseOutput();
    return SDL_SetError("%s: 0x%08x", call, (unsigned)error);
}

static bool PS5_OpenOutput(void)
{
    PS5_VideoAttr attribute;
    void *address = NULL;
    int error;
    if (out.handle >= 0) {
        return true;
    }
    if (out.vulkan) {
        return SDL_SetError("Vulkan has the display: no window surface");
    }
    SDL_COMPILE_TIME_ASSERT(ps5_buffer, sizeof(PS5_VideoBuf) == 32);
    if (PS5_Tilemap_BufferSize(PS5_SURFACE_WIDTH, PS5_SURFACE_HEIGHT) > PS5_BUFFERS_SIZE / 2) {
        return SDL_SetError("the picture does not fit in the video buffers");
    }
    out.tiles = PS5_Tilemap_Create(PS5_SURFACE_WIDTH, PS5_SURFACE_HEIGHT);
    if (!out.tiles) {
        return false;
    }
    error = sceKernelAllocateMainDirectMemory(PS5_BUFFERS_SIZE, 0x20000, 3, &out.physical);
    if (error != 0) {
        /* the way the graphics driver asks for it */
        const intptr_t all = (intptr_t)sceKernelGetDirectMemorySize();
        const int other = sceKernelAllocateDirectMemory(0, all, PS5_BUFFERS_SIZE, 0x20000, 3, &out.physical);
        if (other != 0) {
            intptr_t where = 0;
            size_t largest = 0;
            sceKernelAvailableDirectMemorySize(0, all, 0x20000, &where, &largest);
            PS5_CloseOutput();
            return SDL_SetError("video memory: 0x%08x, 0x%08x; the largest free of %u MB is %u MB", (unsigned)error,
                                (unsigned)other, (unsigned)(all >> 20), (unsigned)(largest >> 20));
        }
    }
    error = sceKernelMapDirectMemory(&address, PS5_BUFFERS_SIZE, 0x33, 0, out.physical, 0x20000);
    if (error != 0) {
        sceKernelReleaseDirectMemory(out.physical, PS5_BUFFERS_SIZE);
        out.physical = 0;
        return PS5_OutputError("sceKernelMapDirectMemory", error);
    }
    out.buffers[0].data = address;
    out.buffers[1].data = (Uint8 *)address + PS5_BUFFERS_SIZE / 2;
    out.frame = 0;
    out.handle = sceVideoOutOpen(0xff, 0, 0, NULL);
    if (out.handle < 0) {
        return PS5_OutputError("sceVideoOutOpen", out.handle);
    }
    error = sceKernelCreateEqueue(&out.queue, "flip queue");
    if (error != 0) {
        out.queue = NULL;
        return PS5_OutputError("sceKernelCreateEqueue", error);
    }
    error = sceVideoOutAddFlipEvent(out.queue, out.handle, 0);
    if (error != 0) {
        return PS5_OutputError("sceVideoOutAddFlipEvent", error);
    }
    error = sceVideoOutSetFlipRate(out.handle, 0);
    if (error != 0) {
        return PS5_OutputError("sceVideoOutSetFlipRate", error);
    }
    SDL_zero(attribute);
    sceVideoOutSetBufferAttribute2(&attribute, 0x8000000022000000ULL, 0, PS5_SURFACE_WIDTH, PS5_SURFACE_HEIGHT, 0, 0, 0);
    error = sceVideoOutRegisterBuffers2(out.handle, 0, 0, out.buffers, 2, &attribute, 0, NULL);
    if (error != 0) {
        return PS5_OutputError("sceVideoOutRegisterBuffers2", error);
    }
    return true;
}

static bool PS5_CreateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, SDL_PixelFormat *format,
                                        void **pixels, int *pitch)
{
    if (!PS5_OpenOutput()) {
        return false;
    }
    SDL_aligned_free(out.pixels);
    out.pixels = SDL_aligned_alloc(32, PS5_SURFACE_WIDTH * PS5_SURFACE_HEIGHT * 4);
    if (!out.pixels) {
        return false;
    }
    SDL_memset(out.pixels, 0, PS5_SURFACE_WIDTH * PS5_SURFACE_HEIGHT * 4);
    *format = SDL_PIXELFORMAT_ABGR8888;
    *pixels = out.pixels;
    *pitch = PS5_SURFACE_WIDTH * 4;
    return true;
}

static bool PS5_UpdateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, const SDL_Rect *rects, int count)
{
    const int buffer = (int)(out.frame % 2);
    struct kevent event;
    int got = 0, error;
    if (!out.pixels || !PS5_OpenOutput()) {
        return SDL_SetError("no window surface");
    }
    PS5_Tilemap_Blit(out.tiles, out.pixels, PS5_SURFACE_WIDTH, out.buffers[buffer].data, buffer, rects, count, 0, 0);
    error = sceVideoOutSubmitFlip(out.handle, buffer, 1, out.frame);
    if (error != 0) {
        return SDL_SetError("sceVideoOutSubmitFlip: 0x%08x", (unsigned)error);
    }
    error = sceKernelWaitEqueue(out.queue, &event, 1, &got, NULL); /* the flip: 60 a second */
    if (error != 0) {
        return SDL_SetError("sceKernelWaitEqueue: 0x%08x", (unsigned)error);
    }
    ++out.frame;
    return true;
}

static void PS5_DestroyWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_aligned_free(out.pixels);
    out.pixels = NULL;
}

/* There is no box to answer: the text as a notification. */
static bool PS5_ShowMessageBox(const SDL_MessageBoxData *data, int *button)
{
    PS5_NotifyRequest *request = (PS5_NotifyRequest *)SDL_calloc(1, sizeof(*request));
    if (!request) {
        return false;
    }
    SDL_snprintf(request->message, sizeof(request->message), "%s", data->message ? data->message : "");
    sceKernelSendNotificationRequest(0, request, sizeof(*request), 0);
    SDL_free(request);
    if (button) {
        *button = data->numbuttons > 0 ? data->buttons[0].buttonID : 0;
    }
    return true;
}

static bool PS5_VideoInit(SDL_VideoDevice *_this)
{
    SDL_DisplayMode mode;
    SDL_zero(mode);
    mode.format = SDL_PIXELFORMAT_ARGB8888;
    mode.w = PS5_OUTPUT_WIDTH;
    mode.h = PS5_OUTPUT_HEIGHT;
    mode.refresh_rate = 60.0f;
    sceSystemServiceHideSplashScreen();
    return SDL_AddBasicVideoDisplay(&mode) != 0;
}

static void PS5_VideoQuit(SDL_VideoDevice *_this)
{
    PS5_CloseOutput();
}

static bool PS5_SetDisplayMode(SDL_VideoDevice *_this, SDL_VideoDisplay *display, SDL_DisplayMode *mode)
{
    return true;
}

static void PS5_PumpEvents(SDL_VideoDevice *_this)
{
    /* the pads are read by the joystick driver */
}

/* A window made for the CPU has the surface's size, any other Mesa's. */
static int PS5_Width(SDL_Window *window)
{
    return SDL_GetBooleanProperty(SDL_GetWindowProperties(window), "khdays.ps5.surface", false) ? PS5_SURFACE_WIDTH
                                                                                               : PS5_OUTPUT_WIDTH;
}

static int PS5_Height(SDL_Window *window)
{
    return PS5_Width(window) * 9 / 16;
}

static void PS5_FillScreen(SDL_Window *window)
{
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_MOVED, 0, 0);
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, PS5_Width(window), PS5_Height(window));
}

static bool PS5_CreateWindow(SDL_VideoDevice *_this, SDL_Window *window, SDL_PropertiesID create_props)
{
    /* always the whole screen, whatever size was asked for; asked for at the surface's size and without Vulkan,
     * it is one the CPU draws. The size asked for is in the properties: SDL has put the display's in window->w. */
    if (SDL_GetNumberProperty(create_props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, 0) == PS5_SURFACE_WIDTH &&
        SDL_GetNumberProperty(create_props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, 0) == PS5_SURFACE_HEIGHT && !out.vulkan &&
        !(window->flags & SDL_WINDOW_VULKAN)) {
        SDL_SetBooleanProperty(SDL_GetWindowProperties(window), "khdays.ps5.surface", true);
    }
    window->x = window->y = 0;
    window->w = PS5_Width(window);
    window->h = PS5_Height(window);
    SDL_SetMouseFocus(window);
    SDL_SetKeyboardFocus(window);
    return true;
}

static void PS5_ShowWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    PS5_FillScreen(window);
    SDL_SetKeyboardFocus(window);
}

static void PS5_SetWindowSize(SDL_VideoDevice *_this, SDL_Window *window)
{
    PS5_FillScreen(window);
}

static SDL_FullscreenResult PS5_SetWindowFullscreen(SDL_VideoDevice *_this, SDL_Window *window,
                                                    SDL_VideoDisplay *display, SDL_FullscreenOp fullscreen)
{
    PS5_FillScreen(window);
    return SDL_FULLSCREEN_SUCCEEDED;
}

static void PS5_GetWindowSizeInPixels(SDL_VideoDevice *_this, SDL_Window *window, int *w, int *h)
{
    *w = PS5_Width(window);
    *h = PS5_Height(window);
}

static void PS5_DestroyWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
}

/* A home screen title has RADV in itself (port/tools/build_ps5_title.py): it can open no library of its own. */
#ifdef KHDAYS_PS5_TITLE
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
#endif

static void PS5_CloseVulkan(SDL_SharedObject *library)
{
#ifndef KHDAYS_PS5_TITLE
    SDL_UnloadObject(library);
#else
    (void)library;
#endif
}

static bool PS5_Vulkan_LoadLibrary(SDL_VideoDevice *_this, const char *path)
{
    VkExtensionProperties *extensions;
    Uint32 count = 0;
    bool surface = false, display = false;
    PFN_vkGetInstanceProcAddr get;

    if (_this->vulkan_config.loader_handle) {
        return SDL_SetError("Vulkan already loaded");
    }
    if (!path) {
        path = SDL_GetHint(SDL_HINT_VULKAN_LIBRARY);
    }
    if (!path) {
        path = "libvulkan.so.1";
    }
    PS5_CloseOutput(); /* Mesa opens VideoOut itself: it must be free */
#ifdef KHDAYS_PS5_TITLE
    _this->vulkan_config.loader_handle = (SDL_SharedObject *)&out; /* only a mark that it is loaded */
    SDL_strlcpy(_this->vulkan_config.loader_path, path, SDL_arraysize(_this->vulkan_config.loader_path));
    get = vk_icdGetInstanceProcAddr;
#else
    _this->vulkan_config.loader_handle = SDL_LoadObject(path);
    if (!_this->vulkan_config.loader_handle) {
        return false;
    }
    SDL_strlcpy(_this->vulkan_config.loader_path, path, SDL_arraysize(_this->vulkan_config.loader_path));
    get = (PFN_vkGetInstanceProcAddr)SDL_LoadFunction(_this->vulkan_config.loader_handle, "vkGetInstanceProcAddr");
#endif
    if (!get) {
        goto fail;
    }
    _this->vulkan_config.vkGetInstanceProcAddr = (SDL_FunctionPointer)get;
    _this->vulkan_config.vkEnumerateInstanceExtensionProperties =
        (SDL_FunctionPointer)get(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!_this->vulkan_config.vkEnumerateInstanceExtensionProperties) {
        SDL_SetError("no vkEnumerateInstanceExtensionProperties in %s", path);
        goto fail;
    }
    extensions = SDL_Vulkan_CreateInstanceExtensionsList(
        (PFN_vkEnumerateInstanceExtensionProperties)_this->vulkan_config.vkEnumerateInstanceExtensionProperties,
        &count);
    if (!extensions) {
        goto fail;
    }
    for (Uint32 i = 0; i < count; ++i) {
        surface |= SDL_strcmp(extensions[i].extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0;
        display |= SDL_strcmp(extensions[i].extensionName, VK_KHR_DISPLAY_EXTENSION_NAME) == 0;
    }
    SDL_free(extensions);
    out.vulkan = surface && display;
    if (!surface || !display) {
        SDL_SetError("%s has no " VK_KHR_SURFACE_EXTENSION_NAME " or " VK_KHR_DISPLAY_EXTENSION_NAME, path);
        goto fail;
    }
    return true;

fail:
    PS5_CloseVulkan(_this->vulkan_config.loader_handle);
    _this->vulkan_config.loader_handle = NULL;
    return false;
}

static void PS5_Vulkan_UnloadLibrary(SDL_VideoDevice *_this)
{
    if (_this->vulkan_config.loader_handle) {
        PS5_CloseVulkan(_this->vulkan_config.loader_handle);
        _this->vulkan_config.loader_handle = NULL;
    }
}

static char const *const *PS5_Vulkan_GetInstanceExtensions(SDL_VideoDevice *_this, Uint32 *count)
{
    static const char *const names[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME };
    if (count) {
        *count = SDL_arraysize(names);
    }
    return names;
}

static bool PS5_Vulkan_CreateSurface(SDL_VideoDevice *_this, SDL_Window *window, VkInstance instance,
                                     const struct VkAllocationCallbacks *allocator, VkSurfaceKHR *surface)
{
    if (!_this->vulkan_config.loader_handle) {
        return SDL_SetError("Vulkan is not loaded");
    }
    return SDL_Vulkan_Display_CreateSurface((void *)_this->vulkan_config.vkGetInstanceProcAddr, instance, allocator,
                                            surface);
}

static void PS5_Vulkan_DestroySurface(SDL_VideoDevice *_this, VkInstance instance, VkSurfaceKHR surface,
                                      const struct VkAllocationCallbacks *allocator)
{
    if (_this->vulkan_config.loader_handle) {
        SDL_Vulkan_DestroySurface_Internal((void *)_this->vulkan_config.vkGetInstanceProcAddr, instance, surface,
                                           allocator);
    }
}

static void PS5_DeleteDevice(SDL_VideoDevice *device)
{
    SDL_free(device);
}

static SDL_VideoDevice *PS5_CreateDevice(void)
{
    SDL_VideoDevice *device = (SDL_VideoDevice *)SDL_calloc(1, sizeof(*device));
    if (!device) {
        return NULL;
    }
    device->VideoInit = PS5_VideoInit;
    device->VideoQuit = PS5_VideoQuit;
    device->SetDisplayMode = PS5_SetDisplayMode;
    device->PumpEvents = PS5_PumpEvents;
    device->CreateSDLWindow = PS5_CreateWindow;
    device->ShowWindow = PS5_ShowWindow;
    device->SetWindowSize = PS5_SetWindowSize;
    device->SetWindowFullscreen = PS5_SetWindowFullscreen;
    device->GetWindowSizeInPixels = PS5_GetWindowSizeInPixels;
    device->DestroyWindow = PS5_DestroyWindow;
    device->CreateWindowFramebuffer = PS5_CreateWindowFramebuffer;
    device->UpdateWindowFramebuffer = PS5_UpdateWindowFramebuffer;
    device->DestroyWindowFramebuffer = PS5_DestroyWindowFramebuffer;
    device->Vulkan_LoadLibrary = PS5_Vulkan_LoadLibrary;
    device->Vulkan_UnloadLibrary = PS5_Vulkan_UnloadLibrary;
    device->Vulkan_GetInstanceExtensions = PS5_Vulkan_GetInstanceExtensions;
    device->Vulkan_CreateSurface = PS5_Vulkan_CreateSurface;
    device->Vulkan_DestroySurface = PS5_Vulkan_DestroySurface;
    device->free = PS5_DeleteDevice;
    device->device_caps = VIDEO_DEVICE_CAPS_FULLSCREEN_ONLY;
    return device;
}

VideoBootStrap PS5_bootstrap = { "ps5", "PS5 video driver (Vulkan on VideoOut)", PS5_CreateDevice, PS5_ShowMessageBox, false };

#endif /* SDL_VIDEO_DRIVER_PS5 */
